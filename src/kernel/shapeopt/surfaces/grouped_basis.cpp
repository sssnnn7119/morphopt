#include "shapeopt/surfaces/grouped_basis.h"

#include <torch/csrc/autograd/custom_function.h>

#include <cstring>
#include "shapeopt/surfaces/bsp_surface.h"

namespace morphopt
{
    namespace
    {
        using torch::autograd::AutogradContext;
        using torch::autograd::variable_list;

        /// Fixed control-to-sample map for one range of stencil widths.
        struct BasisProduct : torch::autograd::Function<BasisProduct>
        {
            /// Evaluate all components with a single gather of the control field.
            ///
            /// @param[in,out] p_ctx Retains fixed stencils, independent of the control values.
            /// @param[in] p_controls Control coordinates (control, xyz).
            /// @param[in] p_ids Control indices (width, sample).
            /// @param[in] p_weights Fixed coefficients (component, width, sample).
            /// @return Values in (component, sample, xyz) order.
            static Tensor forward(AutogradContext *p_ctx, const Tensor &p_controls, const Tensor &p_ids,
                                  const Tensor &p_weights)
            {
                p_ctx->save_for_backward({p_ids, p_weights});
                p_ctx->saved_data["count"] = p_controls.size(0);
                auto points = p_controls.index_select(0, p_ids.flatten()).view({p_ids.size(0), p_ids.size(1), 3});
                std::vector<Tensor> values;
                for (const auto &w : p_weights.unbind(0))
                {
                    values.push_back((points * w.unsqueeze(2)).sum(0));
                }
                return at::stack(values);
            }

            /// Apply the transpose and accumulate contributions sharing a control index.
            ///
            /// @param[in] p_ctx Fixed weights and indices from forward.
            /// @param[in] p_grad Gradient in (component, sample, xyz) order.
            /// @return Control gradient and empty gradients for the fixed stencil.
            static variable_list backward(AutogradContext *p_ctx, const variable_list &p_grad)
            {
                auto saved = p_ctx->get_saved_variables();
                auto ids = saved[0];
                auto weights = saved[1];
                auto grad = p_grad[0];
                auto result = at::zeros({p_ctx->saved_data["count"].toInt(), 3}, grad.options());
                if (weights.size(0) == 5 && !at::GradMode::is_enabled())
                {
                    // For first-order fairness only, skip zero rows. A zero gradient can still
                    // have a nonzero derivative when building a higher-order graph.
                    auto active = at::nonzero(grad.ne(0).any({0, 2})).flatten();
                    if (!active.numel())
                    {
                        return {result, {}, {}};
                    }
                    ids = ids.index_select(1, active);
                    weights = weights.index_select(2, active);
                    grad = grad.index_select(1, active);
                }
                auto contributions = weights[0].unsqueeze(2) * grad[0];
                for (int64_t k = 1; k < weights.size(0); ++k)
                {
                    contributions.addcmul_(weights[k].unsqueeze(2), grad[k]);
                }
                result.index_add_(0, ids.flatten(), contributions.reshape({-1, 3}));
                return {result, {}, {}};
            }
        };
    }

    GroupedBasis::GroupedBasis(const cpgeo_basis_value &p_basis, bool p_second, const at::Device &p_device)
    {
        const auto *offsets = p_basis.m_query_point_offsets;
        const int64_t n = p_basis.m_query_count;
        std::vector<int64_t> counts(n);
        std::map<int64_t, int64_t> histogram;
        for (int64_t i = 0; i < n; ++i)
        {
            int64_t width = offsets[i + 1] - offsets[i];
            detail::require(width > 0, "Empty CPGEO basis stencil");
            counts[i] = width;
            ++histogram[width];
        }
        // Minimize padded entries over at most three contiguous width ranges.
        std::vector<std::pair<int64_t, int64_t>> groups;
        int64_t end = 0;
        for (auto [width, size] : histogram)
        {
            groups.emplace_back(width, end += size);
        }
        if (groups.size() > 3)
        {
            int64_t best = std::numeric_limits<int64_t>::max();
            std::size_t left = 0, right = 0;
            for (std::size_t i = 0; i + 2 < groups.size(); ++i)
            {
                for (std::size_t j = i + 1; j + 1 < groups.size(); ++j)
                {
                    const auto [a, u] = groups[i];
                    const auto [b, v] = groups[j];
                    auto cost = a * u + b * (v - u) + groups.back().first * (n - v);
                    if (cost < best)
                    {
                        left = i;
                        right = j;
                        best = cost;
                    }
                }
            }
            groups = {groups[left], groups[right], groups.back()};
        }
        auto order = at::tensor(counts, at::kLong).to(p_device).argsort();
        this->m_order = order.argsort();
        auto rows = order.cpu();
        int64_t begin = 0;
        const int64_t terms = p_second ? 5 : 3;
        for (auto [width, stop] : groups)
        {
            const int64_t count = stop - begin;
            auto ids = at::empty({width, count}, at::kInt);
            auto weights = at::zeros({terms, width, count}, at::kDouble);
            auto id = ids.accessor<int, 2>();
            auto w = weights.accessor<double, 3>();
            for (int64_t j = 0; j < count; ++j)
            {
                int64_t row = rows.data_ptr<int64_t>()[begin + j];
                for (int64_t k = 0; k < width; ++k)
                {
                    auto entry = offsets[row] + (k < counts[row] ? k : 0);
                    id[k][j] = p_basis.m_control_indices[entry];
                    if (k >= counts[row])
                    {
                        continue;
                    }
                    const int offset = p_second ? 0 : 1;
                    w[offset][k][j] = p_basis.m_first[2 * entry];
                    w[offset + 1][k][j] = p_basis.m_first[2 * entry + 1];
                    if (p_second)
                    {
                        w[2][k][j] = p_basis.m_second[4 * entry];
                        w[3][k][j] = p_basis.m_second[4 * entry + 1];
                        w[4][k][j] = p_basis.m_second[4 * entry + 3];
                    }
                    else
                    {
                        w[0][k][j] = p_basis.m_value[entry];
                    }
                }
            }
            this->m_groups.emplace_back(ids.to(p_device), weights.to(p_device));
            begin = stop;
        }
    }

    GroupedBasis::GroupedBasis(Tensor p_ids, Tensor p_weights)
    {
        m_groups.emplace_back(std::move(p_ids), std::move(p_weights));
    }

    Tensor GroupedBasis::operator()(const Tensor &p_controls) const
    {
        std::vector<Tensor> products;
        // Autograd visits sibling gathers in reverse creation order. Accumulate
        // control cotangents in the same order as the packed forward blocks.
        for (auto it = m_groups.rbegin(); it != m_groups.rend(); ++it)
        {
            const auto &[ids, weights] = *it;
            products.push_back(BasisProduct::apply(p_controls, ids, weights));
        }
        std::reverse(products.begin(), products.end());
        auto result = m_order.defined() ? at::cat(products, 1).index_select(1, m_order) : products.front();
        if (result.size(0) == 3)
        {
            result = at::stack({result[1], result[2], result[0]});
        }
        return result.transpose(0, 1);
    }

    std::pair<Tensor, Tensor> ShapeSamples::geometry(const Tensor &p_controls, bool p_cavity) const
    {
        if (!m_basis)
        {
            return {m_origin, p_cavity ? m_fixed_normals : -m_fixed_normals};
        }
        const auto field = (*m_basis)(p_controls).unbind(1);
        const auto n = at::cross(field[1], p_cavity ? field[0] : -field[0], 1);
        return {field[2], n / (n.norm(2, 1, true) + 1e-8)};
    }

    Tensor ShapeSamples::project(const Tensor &p_points) const
    {
        if (!m_active)
        {
            return m_origin;
        }
        if (m_bsp)
        {
            return m_bsp->project(p_points, m_origin);
        }
        auto primary = p_points.index_select(0, this->m_primary);
        return at::bmm(this->m_linear, primary.unsqueeze(2)).squeeze(2) + this->m_translation;
    }

    ShapeSamples::ShapeSamples(const ControlMesh &p_mesh, const Tensor &p_gradient, const at::Device &p_device,
                               bool p_active, bool p_fairness)
    {
        m_active = p_active;
        if (p_active)
        {
            m_gradient = p_gradient.to(p_device);
        }
        if (p_mesh.is_discrete())
        {
            const auto [area, normals] = p_mesh.vertex_geometry();
            m_area = area.to(p_device);
            m_fixed_normals = normals.to(p_device);
            m_origin = p_mesh.control_points().to(p_device);
            return;
        }
        if (p_mesh.m_bsp)
        {
            m_bsp = p_mesh.m_bsp;
            m_origin = m_bsp->m_controls.to(p_device);
            const int rows = 2 * m_bsp->m_rows, columns = 2 * m_bsp->m_columns;
            auto [indices, weights] = m_bsp->basis(rows, columns);
            indices = indices.to(p_device);
            weights = weights.to(p_device);
            m_basis.emplace(indices, weights.narrow(0, 0, 3));
            auto fields = (*m_basis)(m_origin);
            m_area = at::cross(fields.select(1, 0), fields.select(1, 1), 1).norm(2, 1) / ((rows - 1) * columns);
            m_area.narrow(0, 0, columns).mul_(.5);
            m_area.narrow(0, (rows - 1) * columns, columns).mul_(.5);
            if (p_fairness && p_active)
            {
                m_derivatives.emplace(indices, weights.narrow(0, 1, 5));
                m_quadrature = m_area;
            }
            return;
        }
        const auto &state = *p_mesh.m_snapshot;
        const auto &mesh = state.m_control_mesh;
        const auto &map = state.m_symmetry;
        const auto n = int64_t(mesh.m_vertex_count);
        detail::require(!p_active || p_gradient.sizes() == at::IntArrayRef({n, 3}), "Missing control sensitivities");
        m_origin = at::from_blob(const_cast<double *>(mesh.m_vertices), {n, 3}, at::kDouble).clone().to(p_device);
        if (p_active)
        {
            auto primary = at::arange(n, at::kLong);
            // The full linear map is necessary for rotations and combined mirror/rotation groups.
            auto linear = at::eye(3, at::kDouble).repeat({n, 1, 1});
            auto translation = at::zeros({n, 3}, at::kDouble);
            for (size_t i = 0; i < map.m_relation_count; ++i)
            {
                const auto *relation = map.m_relations + 3 * i;
                const auto *matrix = map.m_transforms + 16 * relation[2];
                const auto image = relation[1];
                primary.data_ptr<int64_t>()[image] = relation[0];
                for (int axis = 0; axis < 3; ++axis)
                {
                    std::copy_n(matrix + 4 * axis, 3, linear.data_ptr<double>() + 9 * image + 3 * axis);
                    translation.data_ptr<double>()[3 * image + axis] = matrix[4 * axis + 3];
                }
            }
            const auto &group = *state.m_options.m_constraints;
            for (size_t i = 0; i < group.m_fixed_count; ++i)
            {
                const auto id = group.m_fixed_control_indices[i];
                std::fill_n(linear.data_ptr<double>() + 9 * id, 9, 0.);
                std::copy_n(mesh.m_vertices + 3 * id, 3, translation.data_ptr<double>() + 3 * id);
            }
            this->m_primary = primary.to(p_device);
            this->m_linear = linear.to(p_device);
            this->m_translation = translation.to(p_device);
        }
        // ShapeDerivative contracts the projected controls, so autograd already applies the transpose.
        std::vector<Point> points(n);
        std::memcpy(points.data(), state.m_reference_nodes, n * sizeof(Point));
        const auto *triangles = mesh.m_triangles;
        std::map<std::pair<int, int>, int> midpoints;
        for (int64_t i = 0; i < int64_t(mesh.m_triangle_count); ++i)
        {
            for (int j = 0; j < 3; ++j)
            {
                midpoints.emplace(std::minmax(triangles[3 * i + j], triangles[3 * i + (j + 1) % 3]), 0);
            }
        }
        for (auto &[edge, id] : midpoints)
        {
            id = points.size();
            Point point;
            for (int j = 0; j < 3; ++j)
            {
                point[j] = (points[edge.first][j] + points[edge.second][j]) / 2;
            }
            const double length = std::sqrt(point[0] * point[0] + point[1] * point[1] + point[2] * point[2]);
            for (auto &v : point)
            {
                v /= length;
            }
            points.push_back(point);
        }
        const int64_t count = int64_t(mesh.m_triangle_count);
        std::vector<std::array<int64_t, 3>> faces(count * 4);
        for (int64_t i = 0; i < count; ++i)
        {
            const int a = triangles[3 * i + 0], b = triangles[3 * i + 1], c = triangles[3 * i + 2];
            const int ab = midpoints.at(std::minmax(a, b)), bc = midpoints.at(std::minmax(b, c)),
                      ca = midpoints.at(std::minmax(c, a));
            faces[i] = {a, ca, ab};
            faces[count + i] = {b, ab, bc};
            faces[2 * count + i] = {c, bc, ca};
            faces[3 * count + i] = {ab, ca, bc};
        }
        m_basis.emplace(*p_mesh.basis(points, CPGEO_BASIS_FIRST), false, p_device);
        m_faces =
            at::from_blob(faces.data(), {int64_t(faces.size()), 3}, at::kLong).to(p_device, at::kLong, false, true);
        const auto &indices = m_faces;
        auto positions = reference_positions();
        auto corners = positions.index_select(0, indices.flatten()).view({-1, 3, 3});
        auto a = corners.select(1, 0);
        auto weights = at::cross(corners.select(1, 1) - a, corners.select(1, 2) - a, 1).norm(2, 1) / 6;
        this->m_area = at::zeros({positions.size(0)}, positions.options());
        for (int i = 0; i < 3; ++i)
        {
            this->m_area.index_add_(0, indices.select(1, i), weights);
        }
        if (!p_fairness || !p_active)
        {
            return;
        }

        std::vector<Point> sites;
        std::vector<double> quadrature;
        sites.reserve(faces.size() * 3);
        quadrature.reserve(faces.size() * 3);
        for (const auto &face : faces)
        {
            const auto &a = points[face[0]], &b = points[face[1]], &d = points[face[2]];
            const double det = std::abs(a[0] * (b[1] * d[2] - b[2] * d[1]) + a[1] * (b[2] * d[0] - b[0] * d[2]) +
                                        a[2] * (b[0] * d[1] - b[1] * d[0]));
            for (auto id : face)
            {
                Point q;
                for (int k = 0; k < 3; ++k)
                {
                    q[k] = (a[k] + b[k] + d[k] + 3 * points[id][k]) / 6;
                }
                const auto length = std::hypot(q[0], q[1], q[2]);
                for (auto &v : q)
                {
                    v /= length;
                }
                sites.push_back(q);
                // The chart u=2x/(1-z), v=2y/(1-z) has area factor (1-z)^2 / 4.
                double factor = 0.5 * (1 - q[2]);
                quadrature.push_back(det / (6 * length * length * length * factor * factor));
            }
        }
        m_derivatives.emplace(*p_mesh.basis(sites, CPGEO_BASIS_SECOND), true, p_device);
        auto derivatives = (*m_derivatives)(m_origin);
        m_quadrature = at::cross(derivatives.select(1, 0), derivatives.select(1, 1), 1).norm(2, 1) *
                       at::tensor(quadrature, at::kDouble).to(p_device);
    }
}
