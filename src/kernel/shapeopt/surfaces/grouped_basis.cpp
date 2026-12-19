#include "shapeopt/surfaces/grouped_basis.h"

#include <torch/csrc/autograd/autograd.h>
#include <torch/csrc/autograd/custom_function.h>

#include <numeric>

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
                for (long k = 1; k < weights.size(0); ++k)
                {
                    contributions.addcmul_(weights[k].unsqueeze(2), grad[k]);
                }
                result.index_add_(0, ids.flatten(), contributions.reshape({-1, 3}));
                return {result, {}, {}};
            }
        };
    }

    GroupedBasis::GroupedBasis(const py::object &p_basis, bool p_second, const at::Device &p_device)
    {
        auto offsets = p_basis.attr("query_point_offsets").cast<Array<long>>();
        auto columns = p_basis.attr("control_indices").cast<Array<long>>();
        auto first = p_basis.attr("first").cast<Array<double>>();
        auto second = p_basis.attr(p_second ? "second" : "value").cast<Array<double>>();
        const long n = offsets.size() - 1;
        Array<long> counts(n);
        std::map<long, long> histogram;
        for (long i = 0; i < n; ++i)
        {
            long width = offsets.at(i + 1) - offsets.at(i);
            detail::require(width > 0, "Empty CPGEO basis stencil");
            counts.mutable_at(i) = width;
            ++histogram[width];
        }
        // Minimize padded entries over at most three contiguous width ranges.
        std::vector<std::pair<long, long>> groups;
        long end = 0;
        for (auto [width, size] : histogram)
        {
            groups.emplace_back(width, end += size);
        }
        if (groups.size() > 3)
        {
            long best = std::numeric_limits<long>::max();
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
        auto order = tensor(counts, p_device).argsort();
        this->m_order = order.argsort();
        auto rows = order.cpu();
        long begin = 0;
        const long terms = p_second ? 5 : 3;
        for (auto [width, stop] : groups)
        {
            const long count = stop - begin;
            Array<int> ids({width, count});
            Array<double> weights({terms, width, count});
            std::fill_n(weights.mutable_data(), weights.size(), 0.);
            for (long j = 0; j < count; ++j)
            {
                long row = rows.data_ptr<long>()[begin + j];
                for (long k = 0; k < width; ++k)
                {
                    long entry = offsets.at(row) + (k < counts.at(row) ? k : 0);
                    ids.mutable_at(k, j) = columns.at(entry);
                    if (k >= counts.at(row))
                    {
                        continue;
                    }
                    long offset = p_second ? 0 : 1;
                    weights.mutable_at(offset, k, j) = first.at(entry, 0);
                    weights.mutable_at(offset + 1, k, j) = first.at(entry, 1);
                    if (p_second)
                    {
                        weights.mutable_at(2, k, j) = second.at(entry, 0, 0);
                        weights.mutable_at(3, k, j) = second.at(entry, 0, 1);
                        weights.mutable_at(4, k, j) = second.at(entry, 1, 1);
                    }
                    else
                    {
                        weights.mutable_at(0, k, j) = second.at(entry);
                    }
                }
            }
            this->m_groups.emplace_back(tensor(ids, p_device), tensor(weights, p_device));
            begin = stop;
        }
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
        auto result = at::cat(products, 1).index_select(1, m_order);
        if (result.size(0) == 3)
        {
            result = at::stack({result[1], result[2], result[0]});
        }
        return result.transpose(0, 1);
    }

    void ControlMesh::bind_samples(const py::object &p_nodes)
    {
        auto np = py::module_::import("numpy");
        auto order = np.attr("argsort")(m_volume_ids);
        m_volume_ids = m_volume_ids[order].cast<Array<long>>();
        // The result view uses the same topology as the STL but volume-sorted points.
        m_faces = np.attr("argsort")(order)[m_faces].cast<Array<int>>();
        m_uv = m_uv[order].cast<Array<double>>();
        match_coordinates(p_nodes[m_volume_ids].cast<Array<double>>());
        m_reference = m_model.attr("uv_to_reference")(m_uv).cast<Array<double>>();
        auto basis = m_model.attr("basis_uv")(m_uv, 1);
        auto device = at::Device("cpu");
        GroupedBasis mapping(basis, false, device);
        auto positions =
            mapping(tensor(m_snapshot.attr("control_points").cast<Array<double>>(), device)).select(1, 2).contiguous();
        m_nodes = Array<double>({positions.size(0), 3L}, positions.data_ptr<double>());
        p_nodes.attr("__setitem__")(m_volume_ids, m_nodes);
    }

    void ControlMesh::pullback(const Array<double> &p_nodes)
    {
        auto basis = m_model.attr("basis_uv")(m_uv, 1);
        const auto device = at::Device("cpu");
        GroupedBasis mapping(basis, false, device);
        auto controls = tensor(m_snapshot.attr("control_points").cast<Array<double>>(), device).requires_grad_(true);
        auto field = tensor(p_nodes[m_volume_ids].cast<Array<double>>(), device);
        py::gil_scoped_release release;
        auto positions = mapping(controls).select(1, 2);
        auto gradient = torch::autograd::grad({positions}, {controls}, {field}).front().contiguous();
        m_gradient.resize(controls.size(0));
        for (long i = 0; i < controls.size(0); ++i)
        {
            std::copy_n(gradient.data_ptr<double>() + 3 * i, 3, m_gradient[i].data());
        }
    }

    Tensor ShapeSamples::project(const Tensor &p_points) const
    {
        auto values = p_points.index({m_primary}) * m_mask + m_translation;
        return at::zeros_like(p_points).index_copy(0, m_images, values);
    }

    ShapeSamples::ShapeSamples(const ControlMesh &p_mesh, const at::Device &p_device, bool p_active, bool p_fairness)
    {
        const auto &state = p_mesh.m_snapshot;
        auto controls = state.attr("control_points").cast<Array<double>>();
        this->m_origin = tensor(controls, p_device);
        this->m_gradient = tensor(matrix(p_mesh.m_gradient), p_device);
        Array<long> primary(controls.shape(0));
        std::iota(primary.mutable_data(), primary.mutable_data() + primary.size(), 0L);
        Array<double> mask({controls.shape(0), 3L});
        std::fill_n(mask.mutable_data(), mask.size(), p_active ? 1. : 0.);
        Array<double> translation({controls.shape(0), 3L});
        std::fill_n(translation.mutable_data(), translation.size(), 0.);
        auto correspondence = state.attr("correspondence").cast<Array<long>>();
        auto transforms = state.attr("transforms").cast<Array<double>>();
        for (long i = 0; i < correspondence.shape(0); ++i)
        {
            const long image = correspondence.at(i, 1), action = correspondence.at(i, 2);
            primary.mutable_at(image) = correspondence.at(i, 0);
            for (int axis = 0; axis < 3; ++axis)
            {
                translation.mutable_at(image, axis) = transforms.at(action, axis, 3);
                mask.mutable_at(image, axis) = p_active ? transforms.at(action, axis, axis) : 0.;
            }
        }
        for (auto j : state.attr("fixed_control_indices").cast<std::vector<long>>())
        {
            for (int axis = 0; axis < 3; ++axis)
            {
                mask.mutable_at(j, axis) = 0;
            }
        }
        this->m_translation = at::where(tensor(mask, p_device) == 0, m_origin, tensor(translation, p_device));
        this->m_primary = tensor(primary, p_device);
        m_images = correspondence.size() ? tensor(correspondence, p_device).select(1, 1)
                                         : at::arange(controls.shape(0), m_primary.options());
        m_primary = m_primary.index({m_images});
        this->m_mask = tensor(mask, p_device);

        m_mask = m_mask.index({m_images});
        m_translation = m_translation.index({m_images});
        auto raw = m_gradient.detach().requires_grad_(true);
        {
            py::gil_scoped_release release;
            auto projected = project(raw);
            m_gradient = torch::autograd::grad({projected}, {raw}, {m_gradient}).front();
        }
        auto refs = state.attr("reference_nodes").cast<Array<double>>();
        auto triangles = state.attr("triangles").cast<Array<int>>();
        std::vector<Point> points(refs.shape(0));
        for (long i = 0; i < refs.shape(0); ++i)
        {
            std::copy_n(refs.data(i, 0), 3, points[i].data());
        }
        std::map<std::pair<int, int>, int> midpoints;
        for (long i = 0; i < triangles.shape(0); ++i)
        {
            for (int j = 0; j < 3; ++j)
            {
                midpoints.emplace(std::minmax(triangles.at(i, j), triangles.at(i, (j + 1) % 3)), 0);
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
        const long count = triangles.shape(0);
        std::vector<std::array<long, 3>> faces(count * 4);
        for (long i = 0; i < count; ++i)
        {
            const int a = triangles.at(i, 0), b = triangles.at(i, 1), c = triangles.at(i, 2);
            const int ab = midpoints.at(std::minmax(a, b)), bc = midpoints.at(std::minmax(b, c)),
                      ca = midpoints.at(std::minmax(c, a));
            faces[i] = {a, ca, ab};
            faces[count + i] = {b, ab, bc};
            faces[2 * count + i] = {c, bc, ca};
            faces[3 * count + i] = {ab, ca, bc};
        }
        auto parameters = p_mesh.m_model.attr("reference_to_uv")(matrix(points));
        auto sites = p_mesh.m_model.attr("uv_to_reference")(parameters);
        this->m_basis.emplace(p_mesh.m_model.attr("basis_uv")(parameters, 2), false, p_device);
        auto indices = tensor(matrix(faces), p_device);
        auto positions = (*this->m_basis)(this->m_origin).select(1, 2);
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

        auto np = py::module_::import("numpy");
        auto vertices = sites[matrix(faces)];
        auto rule = np.attr("array")(std::vector<Point>{{4., 1., 1.}, {1., 4., 1.}, {1., 1., 4.}}) / py::float_(6.);
        auto q = np.attr("einsum")("qv,tvi->tqi", rule, vertices);
        auto lengths = np.attr("linalg").attr("norm")(q, py::arg("axis") = 2);
        auto samples = (q.attr("reshape")(-1, 3) / lengths.attr("reshape")(-1, 1));
        auto uv = p_mesh.m_model.attr("reference_to_uv")(samples);
        this->m_derivatives.emplace(p_mesh.m_model.attr("basis_uv")(uv, 2), true, p_device);
        auto sphere = p_mesh.m_model.attr("uv_to_reference")(uv, 1).cast<py::tuple>()[1].cast<Array<double>>();
        auto tangents = sphere.attr("transpose")(2, 0, 1);
        auto area = np.attr("linalg").attr("norm")(np.attr("cross")(tangents[py::int_(0)], tangents[py::int_(1)]),
                                                   py::arg("axis") = 1);
        auto corners_np = vertices.attr("transpose")(1, 0, 2);
        auto first = corners_np[py::int_(0)];
        auto normal = np.attr("cross")(corners_np[py::int_(1)] - first, corners_np[py::int_(2)] - first);
        auto det = np.attr("abs")(np.attr("einsum")("ij,ij->i", first, normal));
        auto reference = det.attr("reshape")(-1, 1) / (py::float_(6.) * lengths.attr("__pow__")(3));
        auto derivatives = (*this->m_derivatives)(this->m_origin);
        this->m_quadrature = at::cross(derivatives.select(1, 0), derivatives.select(1, 1), 1).norm(2, 1) *
                             tensor((reference.attr("reshape")(-1) / area).cast<Array<double>>(), p_device);
    }
}
