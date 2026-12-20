#include "shapeopt/surfaces/control_mesh.h"

#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/grouped_basis.h"
#include "shapeopt/surfaces/mesh_surface.h"
#include "shapeopt/surfaces/npz.h"

#include <ATen/ATen.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace morphopt
{
    namespace
    {
        /// Copy a contiguous CPU tensor into fixed-width rows owned by the surface.
        ///
        /// @param[in] p_values Tensor with one point, face or matrix per row.
        /// @param[in] p_shape Dimensions of a single row.
        /// @return Rows in tensor order.
        template <class Row> std::vector<Row> rows(const at::Tensor &p_values, at::IntArrayRef p_shape)
        {
            const auto size = static_cast<std::size_t>(p_values.size(0));
            detail::require(p_values.sizes().slice(1) == p_shape && p_values.nbytes() == size * sizeof(Row),
                            "Invalid control mesh row shape");
            std::vector<Row> result(size);
            if (size)
            {
                std::memcpy(result.data(), p_values.data_ptr<typename Row::value_type>(), p_values.nbytes());
            }
            return result;
        }
    }

    ControlMesh::ControlMesh(CPGEOSurface &p_surface, const fs::path &p_checkpoint)
    {
        auto mesh = std::exchange(p_surface.m_initial, {});
        if (p_surface.m_is_follower)
        {
            return;
        }
        // Fixed cap geometry comes from the part definition on both startup and resume.
        m_disks = p_surface.m_disks;
        cpgeo::SurfaceOptions options;
        auto &group = options.m_constraints;
        cpgeo::SymmetryMap map;
        std::vector<Point> reference;
        if (p_checkpoint.empty())
        {
            detail::require(!mesh.m_vertices.empty(), "Initial control mesh already consumed: " + p_surface.m_name);
            options.m_influence_count = std::min(options.m_influence_count, mesh.m_vertices.size() - 1);
            group.m_fixed_control_indices = std::move(p_surface.m_fixed);
            group.m_spacing = p_surface.m_init_size;
            group.m_generators = std::move(p_surface.m_generators);
        }
        else
        {
            const auto arrays = load_npz(p_checkpoint);
            mesh = cpgeo::TriangleMesh(rows<Point>(arrays.at("control_points"), {3}),
                                       rows<Face>(arrays.at("cp_faces"), {3}));
            reference = rows<Point>(arrays.at("reference_nodes"), {3});
            detail::require(reference.size() == mesh.m_vertices.size(), "Mismatched CPGEO reference nodes");
            options.m_influence_count = arrays.at("knot_influence_num").item<int64_t>();
            if (arrays.contains("fixed_control_indices"))
            {
                const auto &fixed = arrays.at("fixed_control_indices");
                const auto *indices = fixed.data_ptr<cpgeo::Index>();
                group.m_fixed_control_indices.assign(indices, indices + fixed.numel());
            }
            if (arrays.contains("symmetry_generators"))
            {
                const auto &direction = arrays.at("primary_direction");
                detail::require(direction.numel() == 3, "Invalid CPGEO primary direction");
                group.m_generators = rows<cpgeo::AffineTransform>(arrays.at("symmetry_generators"), {3, 4});
                group.m_spacing = arrays.at("symmetry_spacing").item<double>();
                std::copy_n(direction.data_ptr<double>(), 3, group.m_primary_direction.begin());
                group.m_min_triangle_angle_degrees = arrays.at("min_triangle_angle_degrees").item<double>();
                group.m_max_normal_angle_degrees = arrays.at("max_normal_angle_degrees").item<double>();
                map.m_relations = rows<std::array<cpgeo::Index, 3>>(arrays.at("correspondence"), {3});
                map.m_transforms = rows<cpgeo::AffineTransform>(arrays.at("transforms"), {3, 4});
                map.m_fixed_count = group.m_fixed_control_indices.size();
            }
        }
        m_model = std::make_unique<cpgeo::CPGEO>(std::move(mesh), options, std::move(map), std::move(reference));
        reinitialize(p_surface.m_init_size, p_checkpoint.empty());
    }

    void ControlMesh::reinitialize(double p_spacing, bool p_first)
    {
        auto refresh = [&]
        {
            m_snapshot = m_model->snapshot();
            m_evaluated = m_model->evaluate_reference(m_snapshot.m_reference_nodes).m_positions;
        };
        m_rebuilt = p_first;
        if (!p_first)
        {
            // Reuse the current knots and positions when the support areas remain balanced.
            refresh();
            const auto faces = m_snapshot.m_control_mesh.m_topology.triangles();
            std::vector<Point> centers(faces.size());
            std::vector<double> support(m_evaluated.size());
            for (size_t i = 0; i < centers.size(); ++i)
            {
                auto &q = centers[i];
                for (auto vertex : faces[i])
                {
                    for (int k = 0; k < 3; ++k)
                    {
                        q[k] += m_snapshot.m_reference_nodes[vertex][k];
                    }
                }
                double length = std::hypot(q[0], q[1], q[2]);
                for (auto &v : q)
                {
                    v /= length;
                }
            }
            const auto map = m_model->basis_reference(centers);
            for (size_t i = 0; i < centers.size(); ++i)
            {
                const auto &ids = faces[i];
                auto a = m_evaluated[ids[1]], b = m_evaluated[ids[2]];
                for (int k = 0; k < 3; ++k)
                {
                    a[k] -= m_evaluated[ids[0]][k];
                    b[k] -= m_evaluated[ids[0]][k];
                }
                double area =
                    std::hypot(a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]);
                for (auto j = map.m_query_point_offsets[i]; j < map.m_query_point_offsets[i + 1]; ++j)
                {
                    support[map.m_control_indices[j]] += area;
                }
            }
            auto [lo, hi] = std::minmax_element(support.begin(), support.end());
            m_rebuilt = *hi > 5 * *lo;
        }
        if (m_rebuilt)
        {
            m_model->reconstruct({{p_spacing, 4}, true, 0.1});
            refresh();
        }
        auto mesh = m_model->sample_reference_mesh({p_spacing, 2});
        m_reference = std::move(mesh.m_vertices);
        const auto faces = mesh.m_topology.triangles();
        m_faces.assign(faces.begin(), faces.end());
        m_nodes = m_model->evaluate_reference(m_reference).m_positions;
    }

    ControlMesh::ControlMesh(std::shared_ptr<BspSurface> p_surface, const fs::path &p_checkpoint)
        : m_bsp(std::move(p_surface))
    {
        auto &surface = *m_bsp;
        if (surface.m_is_follower)
        {
            return;
        }
        surface.m_initial_controls = surface.project(surface.m_controls);
        if (!p_checkpoint.empty())
        {
            auto state = load_npz(p_checkpoint);
            const auto &controls = state.at("control_points");
            detail::require(controls.sizes() == surface.m_controls.sizes() &&
                                state.at("degree").item<int>() == surface.m_degree &&
                                state.at("size").equal(at::tensor({surface.m_rows, surface.m_columns}, at::kLong)),
                            "Mismatched BSP control net");
            surface.m_controls = controls.to(at::kDouble);
        }
        else
        {
            surface.m_controls = surface.m_initial_controls;
        }
        const int rows = surface.m_rows, columns = surface.m_columns;
        std::tie(m_indices, m_weights) = surface.basis(rows, columns);
        // Clockwise rings close without a duplicate seam. The cap centers stay on the end planes.
        for (int j = 0; j < columns; ++j)
        {
            const int next = (j + 1) % columns;
            for (int i = 0; i < rows - 1; ++i)
            {
                const int a = i * columns + j, b = i * columns + next;
                m_faces.push_back({a, a + columns, b + columns});
                m_faces.push_back({a, b + columns, b});
            }
            const int top = (rows - 1) * columns;
            m_faces.push_back({rows * columns, j, next});
            m_faces.push_back({rows * columns + 1, top + next, top + j});
        }
        sample_bsp();
    }

    Tensor ControlMesh::bsp_points(const Tensor &p_controls) const
    {
        const auto n = m_bsp->m_columns;
        const auto side = GroupedBasis(m_indices, m_weights.narrow(0, 0, 1))(p_controls).squeeze(1);
        return at::cat({side, side.narrow(0, 0, n).mean(0, true), side.narrow(0, side.size(0) - n, n).mean(0, true)});
    }

    void ControlMesh::sample_bsp()
    {
        const auto nodes = bsp_points(m_bsp->m_controls).contiguous();
        m_nodes.resize(nodes.size(0));
        std::memcpy(m_nodes.data(), nodes.data_ptr<double>(), nodes.nbytes());
    }

    Tensor ControlMesh::node_normals(const Tensor &p_controls) const
    {
        if (is_discrete())
        {
            return vertex_geometry().second.to(p_controls.device());
        }
        const auto field = m_bsp ? GroupedBasis(m_indices, m_weights.narrow(0, 0, 3))(p_controls)
                                 : GroupedBasis(m_model->basis_reference(m_reference, cpgeo::EvaluationOrder::first),
                                                false, p_controls.device())(p_controls);
        auto normals = at::cross(field.select(1, 1), field.select(1, 0), 1);
        normals = normals / normals.norm(2, 1, true);
        if (!m_bsp)
        {
            return normals;
        }
        // Rigid followers may tilt the cylinder. Both cap normals follow its original axis.
        const auto &initial = m_bsp->m_initial_controls;
        const auto width = m_bsp->m_columns;
        auto axis = initial.narrow(0, initial.size(0) - width, width).mean(0) - initial.narrow(0, 0, width).mean(0);
        axis = (axis / axis.norm()).to(normals.options());
        return at::cat({normals, at::stack({axis, -axis})});
    }

    ControlMesh::ControlMesh(const MeshSurface &p_surface) : m_nodes(p_surface.m_vertices), m_faces(p_surface.m_faces)
    {
    }

    std::pair<at::Tensor, at::Tensor> ControlMesh::vertex_geometry() const
    {
        const auto nodes = control_points();
        const auto faces =
            at::from_blob(const_cast<Face *>(m_faces.data()), {int64_t(m_faces.size()), 3}, at::kInt).to(at::kLong);
        const auto corners = nodes.index_select(0, faces.flatten()).view({-1, 3, 3}).unbind(1);
        const auto vectors = at::cross(corners[2] - corners[0], corners[1] - corners[0], 1);
        const auto weights = vectors.norm(2, 1) / 6.;
        auto areas = at::zeros({nodes.size(0)}, nodes.options());
        auto normals = at::zeros_like(nodes);
        for (const auto &ids : faces.unbind(1))
        {
            areas.index_add_(0, ids, weights);
            normals.index_add_(0, ids, vectors);
        }
        return {areas, normals / normals.norm(2, 1, true).clamp_min(1e-15)};
    }

    int64_t ControlMesh::control_count() const
    {
        if (is_discrete())
        {
            return m_nodes.size();
        }
        return m_bsp ? m_bsp->m_controls.size(0) : static_cast<int64_t>(m_snapshot.m_control_mesh.m_vertices.size());
    }

    void ControlMesh::set_control_points(const at::Tensor &p_points)
    {
        if (m_bsp)
        {
            m_bsp->m_controls = p_points;
        }
        else
        {
            m_model->set_control_points(rows<Point>(p_points, {3}));
        }
    }

    at::Tensor ControlMesh::control_points() const
    {
        if (m_bsp)
        {
            return m_bsp->m_controls.clone();
        }
        const auto &points = is_discrete() ? m_nodes : m_snapshot.m_control_mesh.m_vertices;
        return at::from_blob(const_cast<Point *>(points.data()), {int64_t(points.size()), 3}, at::kDouble).clone();
    }

    at::Tensor ControlMesh::map_design_nodes(const at::Tensor &p_controls) const
    {
        if (m_bsp)
        {
            return bsp_points(p_controls);
        }
        // Using increments preserves the exact archived coordinates, independent of summation order.
        const auto origin = control_points();
        detail::require(p_controls.sizes() == origin.sizes(), "Unexpected control layout");
        const auto delta = p_controls - origin;
        auto map = m_model->basis_reference(m_reference);
        const auto count = static_cast<int64_t>(map.nonzero_count());
        std::vector<int64_t> rows(count);
        for (size_t i = 0; i < m_reference.size(); ++i)
        {
            std::fill(rows.begin() + map.m_query_point_offsets[i], rows.begin() + map.m_query_point_offsets[i + 1], i);
        }
        auto columns = at::from_blob(map.m_control_indices.data(), {count}, at::kInt).to(at::kLong);
        auto weights = at::from_blob(map.m_value.data(), {count, 1}, at::kDouble).clone();
        auto base =
            at::from_blob(const_cast<Point *>(m_nodes.data()), {static_cast<int64_t>(m_nodes.size()), 3}, at::kDouble);
        return base.index_add(0, at::tensor(rows, at::kLong), delta.index_select(0, columns) * weights);
    }

    void ControlMesh::save(const fs::path &p_path) const
    {
        if (is_discrete())
        {
            return;
        }
        if (m_bsp)
        {
            const auto degree = m_bsp->m_degree;
            const auto rows = m_bsp->m_rows, columns = m_bsp->m_columns;
            const auto axial = at::arange(-degree, rows + 1, at::kDouble) / (rows - degree);
            const auto angular = at::arange(-degree, columns + degree + 1, at::kDouble) / columns;
            save_npz(p_path,
                     {{"control_points", m_bsp->m_controls},
                      {"size", at::tensor({rows, columns}, at::kLong)},
                      {"degree", at::tensor({degree}, at::kLong)},
                      {"knots_0", axial.clamp(0, 1)},
                      {"knots_1", angular}},
                     {{"basis_types", {"BasisClamped", "BasisCircular"}}});
            return;
        }
        const auto state = m_model->snapshot();
        const auto &mesh = state.m_control_mesh;
        const auto faces = mesh.m_topology.triangles();
        const auto &group = state.m_options.m_constraints;
        const auto &map = state.m_symmetry;
        auto view = []<class T>(const T *data, at::IntArrayRef shape)
        { return at::from_blob(const_cast<T *>(data), shape, c10::CppTypeToScalarType<T>::value); };
        const auto count = int64_t(mesh.m_vertices.size());
        Arrays fields{{"control_points", view(mesh.m_vertices.front().data(), {count, 3})},
                      {"cp_faces", view(faces.front().data(), {int64_t(faces.size()), 3})},
                      {"reference_nodes", view(state.m_reference_nodes.front().data(), {count, 3})},
                      {"knot_influence_num", at::scalar_tensor(int64_t(state.m_options.m_influence_count), at::kLong)}};
        if (!group.m_fixed_control_indices.empty())
        {
            const auto &fixed = group.m_fixed_control_indices;
            fields["fixed_control_indices"] = view(fixed.data(), {int64_t(fixed.size())});
        }
        if (!group.m_generators.empty())
        {
            fields["symmetry_generators"] =
                view(group.m_generators.front().data(), {int64_t(group.m_generators.size()), 3, 4});
            fields["symmetry_spacing"] = at::scalar_tensor(group.m_spacing, at::kDouble);
            fields["primary_direction"] = view(group.m_primary_direction.data(), {3});
            fields["min_triangle_angle_degrees"] = at::scalar_tensor(group.m_min_triangle_angle_degrees, at::kDouble);
            fields["max_normal_angle_degrees"] = at::scalar_tensor(group.m_max_normal_angle_degrees, at::kDouble);
            fields["correspondence"] = view(map.m_relations.front().data(), {int64_t(map.m_relations.size()), 3});
            fields["transforms"] = view(map.m_transforms.front().data(), {int64_t(map.m_transforms.size()), 3, 4});
        }
        save_npz(p_path, fields);
    }
}
