#include "shapeopt/surfaces/control_mesh.h"

#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/grouped_basis.h"
#include "shapeopt/surfaces/mesh_surface.h"
#include "shapeopt/surfaces/npz.h"

#include <ATen/ATen.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace morphopt
{
    namespace
    {
        /// Freeze the control state before an update or archive write.
        /// @param[in] p_model Live CPGEO surface.
        /// @return Independent snapshot.
        Snapshot snapshot(const cpgeo_surface *p_model)
        {
            const cpgeo_snapshot *value = nullptr;
            check_cpgeo(cpgeo_snapshot_create(p_model, &value), "snapshot");
            return Snapshot(value, cpgeo_snapshot_destroy);
        }
    }

    ControlMesh::ControlMesh(const CPGEOSurface &p_surface, const fs::path &p_checkpoint)
    {
        if (p_surface.m_is_follower)
        {
            return;
        }
        cpgeo_surface *model = nullptr;
        cpgeo_surface_options options = CPGEO_SURFACE_OPTIONS_INIT;
        cpgeo_symmetry_group group = CPGEO_SYMMETRY_GROUP_INIT;
        group.m_spacing = p_surface.m_init_size;
        options.m_constraints = &group;
        const auto &generators = p_surface.m_generators;
        group.m_generators = generators.empty() ? nullptr : generators.front().data();
        group.m_generator_count = generators.size();
        if (!p_checkpoint.empty())
        {
            auto arrays = load_npz(p_checkpoint);
            const auto &points = arrays.at("control_points"), &refs = arrays.at("reference_nodes");
            auto faces = arrays.at("cp_faces").to(at::kInt);
            detail::require(points.dim() == 2 && points.size(1) == 3 && refs.sizes() == points.sizes() &&
                                faces.dim() == 2 && faces.size(1) == 3,
                            "Invalid control mesh");
            cpgeo_mesh mesh{size_t(points.size(0)), points.data_ptr<double>(), size_t(faces.size(0)),
                            faces.data_ptr<int>()};
            options.m_influence_count = arrays.at("knot_influence_num").item<int64_t>();
            at::Tensor fixed, relations;
            if (arrays.contains("fixed_control_indices"))
            {
                fixed = arrays.at("fixed_control_indices").to(at::kInt);
                group.m_fixed_count = fixed.numel();
                group.m_fixed_control_indices = fixed.data_ptr<int>();
            }
            cpgeo_symmetry_map map{};
            if (arrays.contains("correspondence"))
            {
                relations = arrays.at("correspondence").to(at::kInt);
                const auto &transforms = arrays.at("transforms");
                detail::require(relations.dim() == 2 && relations.size(1) == 3 && transforms.dim() == 3 &&
                                    transforms.size(1) == 4 && transforms.size(2) == 4,
                                "Invalid symmetry map");
                map = {size_t(relations.size(0)), relations.data_ptr<int>(), size_t(transforms.size(0)),
                       transforms.data_ptr<double>(), group.m_fixed_count};
                options.m_restored_map = &map;
            }
            if (arrays.contains("cap_disks"))
            {
                const auto &disks = arrays.at("cap_disks");
                detail::require(disks.numel() == 8, "Invalid end caps");
                m_disks.resize(2);
                std::memcpy(m_disks.data(), disks.data_ptr<double>(), 8 * sizeof(double));
            }
            check_cpgeo(cpgeo_surface_create_with_reference(&mesh, &options, refs.data_ptr<double>(), &model),
                        "restore");
        }
        else
        {
            const auto &initial = p_surface.m_initial;
            detail::require(!initial.m_points.empty(), "Initial control mesh already consumed: " + p_surface.m_name);
            cpgeo_mesh mesh{initial.m_points.size(), initial.m_points.front().data(), initial.m_faces.size(),
                            initial.m_faces.front().data()};
            group.m_fixed_control_indices = initial.m_fixed.data();
            group.m_fixed_count = initial.m_fixed.size();
            options.m_influence_count = std::min<size_t>(20, mesh.m_vertex_count - 1);
            check_cpgeo(cpgeo_surface_create(&mesh, &options, &model), "create control mesh");
            m_disks = initial.m_disks;
        }
        m_model.reset(model);
        reinitialize(p_surface.m_init_size, p_checkpoint.empty());
    }

    std::vector<Point> ControlMesh::evaluate(const double *p_points, size_t p_count) const
    {
        std::vector<Point> result(p_count);
        check_cpgeo(cpgeo_surface_evaluate_reference(m_model.get(), p_points, p_count,
                                                     {result.front().data(), nullptr, nullptr}),
                    "evaluate");
        return result;
    }

    Basis ControlMesh::basis(const std::vector<Point> &p_points, cpgeo_basis_order p_order) const
    {
        const cpgeo_basis_value *result = nullptr;
        check_cpgeo(
            cpgeo_surface_basis_reference(m_model.get(), p_points.front().data(), p_points.size(), p_order, &result),
            "basis");
        return Basis(result, cpgeo_basis_value_destroy);
    }

    void ControlMesh::reinitialize(double p_spacing, bool p_first)
    {
        auto refresh = [&]
        {
            m_snapshot = snapshot(m_model.get());
            m_evaluated = evaluate(m_snapshot->m_reference_nodes, m_snapshot->m_control_mesh.m_vertex_count);
        };
        m_rebuilt = p_first;
        if (!p_first)
        {
            // Reuse the current knots and positions when the support areas remain balanced.
            refresh();
            const auto &mesh = m_snapshot->m_control_mesh;
            std::vector<Point> centers(mesh.m_triangle_count);
            std::vector<double> support(mesh.m_vertex_count);
            for (size_t i = 0; i < centers.size(); ++i)
            {
                auto &q = centers[i];
                for (int j = 0; j < 3; ++j)
                {
                    for (int k = 0; k < 3; ++k)
                    {
                        q[k] += m_snapshot->m_reference_nodes[3 * mesh.m_triangles[3 * i + j] + k];
                    }
                }
                double length = std::hypot(q[0], q[1], q[2]);
                for (auto &v : q)
                {
                    v /= length;
                }
            }
            auto map = basis(centers, CPGEO_BASIS_VALUE);
            for (size_t i = 0; i < centers.size(); ++i)
            {
                const auto *ids = mesh.m_triangles + 3 * i;
                auto a = m_evaluated[ids[1]], b = m_evaluated[ids[2]];
                for (int k = 0; k < 3; ++k)
                {
                    a[k] -= m_evaluated[ids[0]][k];
                    b[k] -= m_evaluated[ids[0]][k];
                }
                double area =
                    std::hypot(a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]);
                for (auto j = map->m_query_point_offsets[i]; j < map->m_query_point_offsets[i + 1]; ++j)
                {
                    support[map->m_control_indices[j]] += area;
                }
            }
            auto [lo, hi] = std::minmax_element(support.begin(), support.end());
            m_rebuilt = *hi > 5 * *lo;
        }
        if (m_rebuilt)
        {
            cpgeo_reconstruction_options options{{p_spacing, 4}, 1, 0.1};
            check_cpgeo(cpgeo_surface_reconstruct(m_model.get(), &options), "reconstruct");
            refresh();
        }
        const cpgeo_mesh *value = nullptr;
        cpgeo_sampling_options sampling{p_spacing, 2};
        check_cpgeo(cpgeo_surface_sample_reference_mesh(m_model.get(), &sampling, nullptr, 0, 0, &value), "sample");
        std::unique_ptr<const cpgeo_mesh, decltype(&cpgeo_mesh_destroy)> mesh(value, cpgeo_mesh_destroy);
        m_reference.resize(mesh->m_vertex_count);
        m_faces.resize(mesh->m_triangle_count);
        std::memcpy(m_reference.data(), mesh->m_vertices, m_reference.size() * sizeof(Point));
        std::memcpy(m_faces.data(), mesh->m_triangles, m_faces.size() * sizeof(Face));
        m_nodes = evaluate(mesh->m_vertices, mesh->m_vertex_count);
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
        const auto field =
            m_bsp ? GroupedBasis(m_indices, m_weights.narrow(0, 0, 3))(p_controls)
                  : GroupedBasis(*basis(m_reference, CPGEO_BASIS_FIRST), false, p_controls.device())(p_controls);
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
        return m_bsp ? m_bsp->m_controls.size(0) : static_cast<int64_t>(m_snapshot->m_control_mesh.m_vertex_count);
    }

    void ControlMesh::set_control_points(const at::Tensor &p_points)
    {
        if (m_bsp)
        {
            m_bsp->m_controls = p_points;
        }
        else
        {
            check_cpgeo(
                cpgeo_surface_set_control_points(m_model.get(), p_points.data_ptr<double>(), p_points.size(0), false),
                "update controls");
        }
    }

    at::Tensor ControlMesh::control_points() const
    {
        if (is_discrete())
        {
            return at::from_blob(const_cast<Point *>(m_nodes.data()), {int64_t(m_nodes.size()), 3}, at::kDouble)
                .clone();
        }
        if (m_bsp)
        {
            return m_bsp->m_controls.clone();
        }
        const auto &net = m_snapshot->m_control_mesh;
        return at::from_blob(const_cast<double *>(net.m_vertices), {static_cast<int64_t>(net.m_vertex_count), 3},
                             at::kDouble)
            .clone();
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
        const auto map = basis(m_reference, CPGEO_BASIS_VALUE);
        const auto count = static_cast<int64_t>(map->m_nonzero_count);
        std::vector<int64_t> rows(count);
        for (size_t i = 0; i < m_reference.size(); ++i)
        {
            std::fill(rows.begin() + map->m_query_point_offsets[i], rows.begin() + map->m_query_point_offsets[i + 1],
                      i);
        }
        auto columns = at::from_blob(const_cast<int32_t *>(map->m_control_indices), {count}, at::kInt).to(at::kLong);
        auto weights = at::from_blob(const_cast<double *>(map->m_value), {count, 1}, at::kDouble).clone();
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
        auto state = snapshot(m_model.get());
        const auto &mesh = state->m_control_mesh;
        const auto &group = *state->m_options.m_constraints;
        const auto &map = state->m_symmetry;
        auto view = []<class T>(const T *data, at::IntArrayRef shape)
        { return at::from_blob(const_cast<T *>(data), shape, c10::CppTypeToScalarType<T>::value); };
        Arrays fields{
            {"control_points", view(mesh.m_vertices, {int64_t(mesh.m_vertex_count), 3})},
            {"cp_faces", view(mesh.m_triangles, {int64_t(mesh.m_triangle_count), 3})},
            {"reference_nodes", view(state->m_reference_nodes, {int64_t(mesh.m_vertex_count), 3})},
            {"knot_influence_num", at::scalar_tensor(int64_t(state->m_options.m_influence_count), at::kLong)}};
        if (group.m_fixed_count)
        {
            fields["fixed_control_indices"] = view(group.m_fixed_control_indices, {int64_t(group.m_fixed_count)});
        }
        if (group.m_generator_count)
        {
            fields["symmetry_generators"] = view(group.m_generators, {int64_t(group.m_generator_count), 4, 4});
            fields["symmetry_spacing"] = at::scalar_tensor(group.m_spacing, at::kDouble);
            fields["primary_direction"] = view(group.m_primary_direction, {3});
            fields["min_triangle_angle_degrees"] = at::scalar_tensor(group.m_min_triangle_angle_degrees, at::kDouble);
            fields["max_normal_angle_degrees"] = at::scalar_tensor(group.m_max_normal_angle_degrees, at::kDouble);
            fields["correspondence"] = view(map.m_relations, {int64_t(map.m_relation_count), 3});
            fields["transforms"] = view(map.m_transforms, {int64_t(map.m_transform_count), 4, 4});
        }
        if (!m_disks.empty())
        {
            fields["cap_disks"] = view(m_disks.front().data(), {2, 4});
        }
        save_npz(p_path, fields);
    }
}
