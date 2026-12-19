#include "shapeopt/surfaces/control_mesh.h"
#include "shapeopt/surfaces/npz.h"
#include "shapeopt/surfaces/mesh_surface.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include <ATen/ATen.h>
#include <libqhull_r/qhull_ra.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>

namespace morphopt
{
    void check_cpgeo(cpgeo_status p_status, const char *p_operation)
    {
        detail::require(p_status == CPGEO_OK,
                        std::string("CPGEO ") + p_operation + " failed (" + std::to_string(p_status) + ")");
    }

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

        /// Test the physical area influenced by controls at triangle centers.
        /// @param[in] p_mesh Current surface after the previous update.
        /// @return Whether the largest support is over five times the smallest.
        bool imbalanced(const ControlMesh &p_mesh)
        {
            auto state = snapshot(p_mesh.m_model.get());
            const auto &mesh = state->m_control_mesh;
            auto positions = p_mesh.evaluate(state->m_reference_nodes, mesh.m_vertex_count);
            std::vector<Point> centers(mesh.m_triangle_count);
            std::vector<double> support(mesh.m_vertex_count);
            for (size_t i = 0; i < centers.size(); ++i)
            {
                auto &q = centers[i];
                for (int j = 0; j < 3; ++j)
                {
                    for (int k = 0; k < 3; ++k)
                    {
                        q[k] += state->m_reference_nodes[3 * mesh.m_triangles[3 * i + j] + k];
                    }
                }
                double length = std::hypot(q[0], q[1], q[2]);
                for (auto &v : q)
                {
                    v /= length;
                }
            }
            auto map = p_mesh.basis(centers, CPGEO_BASIS_VALUE);
            for (size_t i = 0; i < centers.size(); ++i)
            {
                const auto *ids = mesh.m_triangles + 3 * i;
                auto a = positions[ids[1]], b = positions[ids[2]];
                for (int k = 0; k < 3; ++k)
                {
                    a[k] -= positions[ids[0]][k];
                    b[k] -= positions[ids[0]][k];
                }
                double area =
                    std::hypot(a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]);
                for (auto j = map->m_query_point_offsets[i]; j < map->m_query_point_offsets[i + 1]; ++j)
                {
                    support[map->m_control_indices[j]] += area;
                }
            }
            auto [lo, hi] = std::minmax_element(support.begin(), support.end());
            return *hi > 5 * *lo;
        }

        /// Triangulate one disk with the same planar Delaunay rule used by the Python task.
        /// @param[in] p_xy Cap vertices in local order.
        /// @param[in] p_ids Corresponding control indices.
        /// @param[in] p_top Reverse the winding of the upper cap.
        /// @param[out] p_faces Connectivity including the cap.
        void cap(std::vector<std::array<double, 2>> &p_xy, const std::vector<int> &p_ids, bool p_top,
                 std::vector<Face> &p_faces)
        {
            qhT context{};
            auto *qh = &context;
            qh_zero(qh, stderr);
            char flags[] = "qhull d Qbb Qc Qz Qt Q12";
            int status = qh_new_qhull(qh, 2, p_xy.size(), p_xy.front().data(), false, flags, nullptr, stderr);
            if (!status)
            {
                facetT *facet;
                FORALLfacets
                {
                    if (facet->upperdelaunay)
                    {
                        continue;
                    }
                    vertexT *vertex, **vertexp;
                    Face ids{};
                    int n = 0;
                    FOREACHvertex_(facet->vertices)
                    {
                        ids[n++] = qh_pointid(qh, vertex->point);
                    }
                    auto a = p_xy[ids[0]], b = p_xy[ids[1]], c = p_xy[ids[2]];
                    bool positive = (b[0] - a[0]) * (c[1] - a[1]) > (b[1] - a[1]) * (c[0] - a[0]);
                    if (positive == p_top)
                    {
                        std::swap(ids[0], ids[2]);
                    }
                    p_faces.push_back({p_ids[ids[0]], p_ids[ids[1]], p_ids[ids[2]]});
                }
            }
            qh_freeqhull(qh, !qh_ALL);
            int left, total;
            qh_memfreeshort(qh, &left, &total);
            detail::require(!status, "Cannot triangulate cylinder cap");
        }
    }

    ControlMesh::ControlMesh(const CPGEOSurface &p_surface, const fs::path &p_checkpoint)
    {
        cpgeo_surface *model = nullptr;
        cpgeo_surface_options options = CPGEO_SURFACE_OPTIONS_INIT;
        cpgeo_symmetry_group group = CPGEO_SYMMETRY_GROUP_INIT;
        const double seed = p_surface.m_seed_size;
        group.m_spacing = seed;
        options.m_constraints = &group;
        const auto &generators = p_surface.m_generators;
        group.m_generators = generators.empty() ? nullptr : generators.front().data();
        group.m_generator_count = generators.size();
        auto create = [&](const std::vector<Point> &points, const std::vector<Face> &faces)
        {
            cpgeo_mesh mesh{points.size(), points.front().data(), faces.size(), faces.front().data()};
            options.m_influence_count = std::min<size_t>(20, points.size() - 1);
            check_cpgeo(cpgeo_surface_create(&mesh, &options, &model), "create control mesh");
        };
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
            if (p_surface.m_fix_end_caps)
            {
                const auto &disks = arrays.at("cap_disks");
                detail::require(disks.numel() == 8, "Invalid end caps");
                m_disks.resize(2);
                std::memcpy(m_disks.data(), disks.data_ptr<double>(), 8 * sizeof(double));
            }
            check_cpgeo(cpgeo_surface_create_with_reference(&mesh, &options, refs.data_ptr<double>(), &model),
                        "restore");
        }
        else if (p_surface.m_is_sphere)
        {
            // Use the Python Fibonacci lattice and triangulate in the unit sphere frame.
            const auto radius = p_surface.m_r0;
            const auto count = std::floor(4 * std::numbers::pi * radius * radius / (seed * seed));
            detail::require(count >= 4 && count <= std::numeric_limits<int32_t>::max(),
                            "Invalid sphere control count for radius and seed size");
            std::vector<Point> points(static_cast<size_t>(count));
            for (size_t i = 0; i < points.size(); ++i)
            {
                const double index = i + .5;
                const auto phi = std::acos(1 - 2 * index / count) + 1e-9;
                const auto theta = std::numbers::pi * (1 + std::sqrt(5.)) * index;
                points[i] = {-std::cos(theta) * std::sin(phi), std::sin(theta) * std::sin(phi), std::cos(phi)};
            }
            const cpgeo_mesh *value = nullptr;
            check_cpgeo(cpgeo_triangulate_reference(points.front().data(), points.size(), &value),
                        "triangulate sphere");
            std::unique_ptr<const cpgeo_mesh, decltype(&cpgeo_mesh_destroy)> mesh(value, cpgeo_mesh_destroy);
            // Reference triangles wind outward. Control meshes use the opposite winding.
            std::vector<Face> faces(mesh->m_triangle_count);
            for (size_t i = 0; i < faces.size(); ++i)
            {
                const auto *face = mesh->m_triangles + 3 * i;
                faces[i] = {face[2], face[1], face[0]};
            }
            for (auto &point : points)
            {
                for (int axis = 0; axis < 3; ++axis)
                {
                    point[axis] = p_surface.m_init_location[axis] + radius * point[axis];
                }
            }
            create(points, faces);
        }
        else
        {
            const auto &origin = p_surface.m_init_location;
            const double tau = 2 * std::numbers::pi;
            const int n = std::max(3, int(std::nearbyint(tau * p_surface.m_r0 / seed)));
            const int layers = std::max(1, int(std::nearbyint(p_surface.m_length / seed)));
            std::vector<Point> points;
            std::vector<Face> faces;
            std::vector<int> fixed;
            std::vector<std::array<double, 4>> disks;
            auto ring = [&](double p_z, double p_radius, int p_count)
            {
                for (int j = 0; j < p_count; ++j)
                {
                    double angle = -tau * j / p_count;
                    points.push_back({origin[0] + p_radius * std::cos(angle), origin[1] + p_radius * std::sin(angle),
                                      origin[2] + p_z});
                }
            };
            for (int i = 0; i <= layers; ++i)
            {
                const double z = p_surface.m_length * i / layers;
                double radius = p_surface.m_r0;
                if (p_surface.m_perturbation_L > 0)
                {
                    radius *= 1 + 0.04 * std::cos(2 * (z / p_surface.m_length) * std::numbers::pi *
                                                  (p_surface.m_length / p_surface.m_perturbation_L));
                }
                ring(z, radius, n);
                if (i < layers)
                {
                    for (int j = 0; j < n; ++j)
                    {
                        int a = i * n + j, b = i * n + (j + 1) % n;
                        faces.push_back({a, b, a + n});
                        faces.push_back({b, b + n, a + n});
                    }
                }
            }
            for (int i : {0, layers})
            {
                const double z = i ? p_surface.m_length : 0;
                const double radius = points[i * n][0] - origin[0];
                disks.push_back({origin[0], origin[1], origin[2] + z, radius});
                std::vector<int> ids;
                for (int j = 0; j < n; ++j)
                {
                    ids.push_back(i * n + j);
                }
                const int start = points.size();
                ring(z, 0, 1);
                const int count = std::max(1, int(std::nearbyint(radius / seed)));
                for (int k = 1; k < count; ++k)
                {
                    double r = radius * k / count;
                    ring(z, r, std::max(3, int(std::nearbyint(tau * r / seed))));
                }
                for (int j = start; j < int(points.size()); ++j)
                {
                    ids.push_back(j);
                }
                fixed.insert(fixed.end(), ids.begin(), ids.end());
                std::vector<std::array<double, 2>> xy;
                for (int j : ids)
                {
                    xy.push_back({points[j][0], points[j][1]});
                }
                cap(xy, ids, i != 0, faces);
            }
            if (p_surface.m_fix_end_caps)
            {
                group.m_fixed_control_indices = fixed.data();
                group.m_fixed_count = fixed.size();
                m_disks = std::move(disks);
            }
            create(points, faces);
        }
        m_model.reset(model);
        reinitialize(p_surface, p_checkpoint.empty());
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

    void ControlMesh::reinitialize(const CPGEOSurface &p_surface, bool p_first)
    {
        const auto seed = p_surface.m_seed_size;
        m_rebuilt = p_first || imbalanced(*this);
        if (m_rebuilt)
        {
            cpgeo_reconstruction_options options{{seed, 4}, 1, 0.1};
            check_cpgeo(cpgeo_surface_reconstruct(m_model.get(), &options), "reconstruct");
        }
        m_snapshot = snapshot(m_model.get());
        m_evaluated = evaluate(m_snapshot->m_reference_nodes, m_snapshot->m_control_mesh.m_vertex_count);
        const cpgeo_mesh *value = nullptr;
        cpgeo_sampling_options sampling{seed, 2};
        check_cpgeo(cpgeo_surface_sample_reference_mesh(m_model.get(), &sampling, nullptr, 0, 0, &value), "sample");
        std::unique_ptr<const cpgeo_mesh, decltype(&cpgeo_mesh_destroy)> mesh(value, cpgeo_mesh_destroy);
        m_reference.resize(mesh->m_vertex_count);
        m_faces.resize(mesh->m_triangle_count);
        std::memcpy(m_reference.data(), mesh->m_vertices, m_reference.size() * sizeof(Point));
        std::memcpy(m_faces.data(), mesh->m_triangles, m_faces.size() * sizeof(Face));
        m_nodes = evaluate(mesh->m_vertices, mesh->m_vertex_count);
    }

    ControlMesh::ControlMesh(const MeshSurface &p_surface) : m_nodes(p_surface.m_vertices), m_faces(p_surface.m_faces)
    {
    }

    std::pair<at::Tensor, at::Tensor> ControlMesh::vertex_geometry() const
    {
        const auto nodes = control_points();
        const auto faces =
            at::from_blob(const_cast<Face *>(m_faces.data()), {long(m_faces.size()), 3}, at::kInt).to(at::kLong);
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
            return at::from_blob(const_cast<Point *>(m_nodes.data()), {long(m_nodes.size()), 3}, at::kDouble).clone();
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
        Arrays fields{{"control_points", view(mesh.m_vertices, {long(mesh.m_vertex_count), 3})},
                      {"cp_faces", view(mesh.m_triangles, {long(mesh.m_triangle_count), 3})},
                      {"reference_nodes", view(state->m_reference_nodes, {long(mesh.m_vertex_count), 3})},
                      {"knot_influence_num", at::scalar_tensor(long(state->m_options.m_influence_count), at::kLong)}};
        if (group.m_fixed_count)
        {
            fields["fixed_control_indices"] = view(group.m_fixed_control_indices, {long(group.m_fixed_count)});
        }
        if (group.m_generator_count)
        {
            fields["symmetry_generators"] = view(group.m_generators, {long(group.m_generator_count), 4, 4});
            fields["symmetry_spacing"] = at::scalar_tensor(group.m_spacing, at::kDouble);
            fields["primary_direction"] = view(group.m_primary_direction, {3});
            fields["min_triangle_angle_degrees"] = at::scalar_tensor(group.m_min_triangle_angle_degrees, at::kDouble);
            fields["max_normal_angle_degrees"] = at::scalar_tensor(group.m_max_normal_angle_degrees, at::kDouble);
            fields["correspondence"] = view(map.m_relations, {long(map.m_relation_count), 3});
            fields["transforms"] = view(map.m_transforms, {long(map.m_transform_count), 4, 4});
        }
        if (!m_disks.empty())
        {
            fields["cap_disks"] = view(m_disks.front().data(), {2, 4});
        }
        save_npz(p_path, fields);
    }
}
