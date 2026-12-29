#include "shapeopt/surfaces/shape_samples.h"

#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/surfaces/mesh_surface.h"
#include "utils/validation.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace morphopt
{
    std::tuple<Tensor, Tensor> ShapeSamples::geometry(const Tensor &p_controls, bool p_cavity) const
    {
        if (!m_basis)
        {
            return {m_origin, p_cavity ? m_fixed_normals : -m_fixed_normals};
        }
        const auto field = m_basis(p_controls).unbind(1);
        const auto n = at::cross(field[2], p_cavity ? field[1] : -field[1], 1);
        return {field[0], n / (n.norm(2, 1, true) + 1e-8)};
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
        if (!m_primary.defined())
        {
            return p_points;
        }
        auto primary = p_points.index_select(0, this->m_primary);
        return at::bmm(this->m_linear, primary.unsqueeze(2)).squeeze(2) + this->m_translation;
    }

    ShapeSamples::ShapeSamples(const std::shared_ptr<BaseSurface> &p_surface, const Tensor &p_gradient,
                               const at::Device &p_device, bool p_fairness)
        : m_follower(p_surface->m_is_follower), m_active(p_surface->m_is_updatable)
    {
        if (m_active)
        {
            m_gradient = p_gradient.to(p_device);
        }
        m_bsp = std::dynamic_pointer_cast<const BspSurface>(p_surface);
        p_surface->prepare_samples(*this, p_device, p_fairness);
    }

    void MeshSurface::prepare_samples(ShapeSamples &p_samples, const at::Device &p_device, bool) const
    {
        const auto [area, normals] = vertex_geometry();
        p_samples.m_area = area.to(p_device);
        p_samples.m_fixed_normals = normals.to(p_device);
        p_samples.m_origin = control_points().to(p_device);
    }

    void BspSurface::prepare_samples(ShapeSamples &p_samples, const at::Device &p_device, bool p_fairness) const
    {
        p_samples.m_origin = m_controls.to(p_device);
        const int rows = 2 * m_rows, columns = 2 * m_columns;
        auto [indices, weights] = basis(rows, columns);
        indices = indices.to(p_device);
        weights = weights.to(p_device);
        p_samples.m_basis = ControlPointSurface::Basis{indices, weights.narrow(0, 0, 3)};
        auto fields = p_samples.m_basis(p_samples.m_origin);
        p_samples.m_area = at::cross(fields.select(1, 1), fields.select(1, 2), 1).norm(2, 1) / ((rows - 1) * columns);
        p_samples.m_area.narrow(0, 0, columns).mul_(.5);
        p_samples.m_area.narrow(0, (rows - 1) * columns, columns).mul_(.5);
        if (p_fairness && p_samples.m_active)
        {
            p_samples.m_derivatives = ControlPointSurface::Basis{indices, weights.narrow(0, 1, 5)};
            p_samples.m_quadrature = p_samples.m_area;
        }
    }

    void CPGEOSurface::prepare_samples(ShapeSamples &p_samples, const at::Device &p_device, bool p_fairness) const
    {
        const auto &state = *m_snapshot;
        const auto &mesh = state.m_control_mesh;
        const auto &map = state.m_symmetry;
        const auto n = control_count();
        detail::require(!p_samples.m_active || p_samples.m_gradient.sizes() == at::IntArrayRef({n, 3}),
                        "Missing control sensitivities");
        p_samples.m_origin = control_points().to(p_device);
        if (p_samples.m_active)
        {
            auto primary = at::arange(n, at::kLong);
            // The full linear map is necessary for rotations and combined mirror/rotation groups.
            auto linear = at::eye(3, at::kDouble).repeat({n, 1, 1});
            auto translation = at::zeros({n, 3}, at::kDouble);
            for (size_t i = 0; i < map.m_relation_count; ++i)
            {
                const auto *relation = map.m_relations + 3 * i;
                const auto source = relation[0], image = relation[1];
                const auto *matrix = map.m_transforms + 12 * relation[2];
                primary.data_ptr<int64_t>()[image] = source;
                for (int axis = 0; axis < 3; ++axis)
                {
                    std::copy_n(matrix + 4 * axis, 3, linear.data_ptr<double>() + 9 * image + 3 * axis);
                    translation.data_ptr<double>()[3 * image + axis] = matrix[4 * axis + 3];
                }
            }
            for (const auto id : fixed_indices())
            {
                std::fill_n(linear.data_ptr<double>() + 9 * id, 9, 0.);
                std::copy_n(mesh.m_vertices + 3 * id, 3, translation.data_ptr<double>() + 3 * id);
            }
            p_samples.m_primary = primary.to(p_device);
            p_samples.m_linear = linear.to(p_device);
            p_samples.m_translation = translation.to(p_device);
        }
        // ShapeDerivative contracts the projected controls, so autograd already applies the transpose.
        const auto count = mesh.m_triangle_count;
        std::map<std::pair<int, int>, int> midpoints;
        for (size_t i = 0; i < count; ++i)
        {
            const auto *triangle = mesh.m_triangles + 3 * i;
            for (int j = 0; j < 3; ++j)
            {
                midpoints.emplace(std::minmax(triangle[j], triangle[(j + 1) % 3]), 0);
            }
        }
        std::vector<Point> points;
        points.reserve(mesh.m_vertex_count + midpoints.size());
        points.resize(mesh.m_vertex_count);
        std::memcpy(points.data(), state.m_reference_nodes, points.size() * sizeof(Point));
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
        std::vector<std::array<int64_t, 3>> faces(count * 4);
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto *triangle = mesh.m_triangles + 3 * i;
            const auto a = triangle[0], b = triangle[1], c = triangle[2];
            const int ab = midpoints.at(std::minmax(a, b)), bc = midpoints.at(std::minmax(b, c)),
                      ca = midpoints.at(std::minmax(c, a));
            faces[i] = {a, ca, ab};
            faces[count + i] = {b, ab, bc};
            faces[2 * count + i] = {c, bc, ca};
            faces[3 * count + i] = {ab, ca, bc};
        }
        p_samples.m_basis = grouped_basis(points, false, p_device);
        p_samples.m_faces =
            at::from_blob(faces.data(), {int64_t(faces.size()), 3}, at::kLong).to(p_device, at::kLong, false, true);
        const auto &indices = p_samples.m_faces;
        auto positions = p_samples.reference_positions();
        auto corners = positions.index_select(0, indices.flatten()).view({-1, 3, 3});
        auto a = corners.select(1, 0);
        auto weights = at::cross(corners.select(1, 1) - a, corners.select(1, 2) - a, 1).norm(2, 1) / 6;
        p_samples.m_area = at::zeros({positions.size(0)}, positions.options());
        for (int i = 0; i < 3; ++i)
        {
            p_samples.m_area.index_add_(0, indices.select(1, i), weights);
        }
        if (!p_fairness || !p_samples.m_active)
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
        p_samples.m_derivatives = grouped_basis(sites, true, p_device);
        auto derivatives = p_samples.m_derivatives(p_samples.m_origin);
        p_samples.m_quadrature = at::cross(derivatives.select(1, 0), derivatives.select(1, 1), 1).norm(2, 1) *
                                 at::tensor(quadrature, at::kDouble).to(p_device);
    }
}
