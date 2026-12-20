#include "shapeopt/surfaces/cpgeo_surface.h"

#include "shapeopt/surfaces/base_constraints.h"
#include "utils/npz.h"
#include "utils/validation.h"

#include <ATen/ATen.h>
#include <libqhull_r/qhull_ra.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <utility>

namespace morphopt
{
    namespace
    {
        /// Borrow tightly packed rows for a synchronous CPGEO call.
        ///
        /// @param[in] p_rows Contiguous Cartesian coordinates or triangle indices.
        /// @return Flat view valid until the rows are modified or destroyed.
        template <class T> std::span<const T> cpgeo_data(const std::vector<std::array<T, 3>> &p_rows)
        {
            static_assert(sizeof(std::array<T, 3>) == 3 * sizeof(T));
            return {p_rows.empty() ? nullptr : p_rows.front().data(), 3 * p_rows.size()};
        }

        /// Borrow contiguous CPU rows for the duration of a CPGEO call.
        ///
        /// @param[in] p_values Coordinates, indices or affine transforms.
        /// @param[in] p_shape Dimensions after the leading row count.
        /// @return Flat view into the original tensor.
        template <class T> std::span<const T> values(const at::Tensor &p_values, at::IntArrayRef p_shape)
        {
            detail::require(p_values.device().is_cpu() && p_values.is_contiguous() &&
                                p_values.sizes().slice(1) == p_shape,
                            "Invalid control mesh array");
            return {p_values.data_ptr<T>(), static_cast<size_t>(p_values.numel())};
        }
    }

    std::unique_ptr<CPGEOSurface> CPGEOSurface::initialize_sphere(const std::string &p_name, bool p_updatable,
                                                                  double p_radius, double p_seed,
                                                                  std::array<double, 3> p_location)
    {
        detail::require(p_radius > 0 && p_seed > 0, "Invalid sphere dimensions");
        auto surface = std::unique_ptr<CPGEOSurface>(new CPGEOSurface(p_name, p_updatable, p_seed));
        // Use the Python Fibonacci lattice and triangulate in the unit sphere frame.
        const auto count = std::floor(4 * std::numbers::pi * p_radius * p_radius / (p_seed * p_seed));
        detail::require(count >= 4 && count <= std::numeric_limits<int32_t>::max(),
                        "Invalid sphere control count for radius and seed size");
        auto &points = surface->m_initial.m_vertices;
        points.resize(static_cast<size_t>(count));
        for (size_t i = 0; i < points.size(); ++i)
        {
            const double index = i + .5;
            const auto phi = std::acos(1 - 2 * index / count) + 1e-9;
            const auto theta = std::numbers::pi * (1 + std::sqrt(5.)) * index;
            points[i] = {-std::cos(theta) * std::sin(phi), std::sin(theta) * std::sin(phi), std::cos(phi)};
        }
        // Reference triangles wind outward. Control meshes use the opposite winding.
        const auto mesh = cpgeo::api::triangulate_reference(cpgeo_data(points));
        auto &faces = surface->m_initial.m_faces;
        faces.reserve(mesh->m_triangle_count);
        for (size_t i = 0; i < mesh->m_triangle_count; ++i)
        {
            const auto *face = mesh->m_triangles + 3 * i;
            faces.push_back({face[1], face[0], face[2]});
        }
        for (auto &point : points)
        {
            for (int axis = 0; axis < 3; ++axis)
            {
                point[axis] = p_location[axis] + p_radius * point[axis];
            }
        }
        return surface;
    }

    std::unique_ptr<CPGEOSurface> CPGEOSurface::initialize_cylinder(const std::string &p_name, bool p_updatable,
                                                                    double p_radius, double p_length, double p_seed,
                                                                    std::array<double, 3> p_location,
                                                                    double p_perturbation, bool p_fixed)
    {
        detail::require(p_radius > 0 && p_length > 0 && p_seed > 0, "Invalid cylinder dimensions");
        auto surface = std::unique_ptr<CPGEOSurface>(new CPGEOSurface(p_name, p_updatable, p_seed));
        const double tau = 2 * std::numbers::pi;
        const int n = std::max(3, int(std::nearbyint(tau * p_radius / p_seed)));
        const int layers = std::max(1, int(std::nearbyint(p_length / p_seed)));
        auto &points = surface->m_initial.m_vertices;
        auto &faces = surface->m_initial.m_faces;
        const auto rings = std::max(1, int(std::nearbyint(p_radius / p_seed)));
        const auto point_count = size_t(n) * (layers + 1 + rings) + 2;
        points.reserve(point_count);
        faces.reserve(2 * point_count - 4);
        auto ring = [&](double p_z, double p_r, int p_count)
        {
            for (int j = 0; j < p_count; ++j)
            {
                double angle = -tau * j / p_count;
                points.push_back({p_location[0] + p_r * std::cos(angle), p_location[1] + p_r * std::sin(angle),
                                  p_location[2] + p_z});
            }
        };
        for (int i = 0; i <= layers; ++i)
        {
            const double z = p_length * i / layers;
            double radius = p_radius;
            if (p_perturbation > 0)
            {
                radius *= 1 + 0.04 * std::cos(2 * (z / p_length) * std::numbers::pi * (p_length / p_perturbation));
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
            const double z = i ? p_length : 0;
            const double radius = points[i * n][0] - p_location[0];
            const int start = points.size();
            ring(z, 0, 1);
            const int count = std::max(1, int(std::nearbyint(radius / p_seed)));
            for (int k = 1; k < count; ++k)
            {
                double r = radius * k / count;
                ring(z, r, std::max(3, int(std::nearbyint(tau * r / p_seed))));
            }
            std::vector<int> ids(n + points.size() - start);
            std::iota(ids.begin(), ids.begin() + n, i * n);
            std::iota(ids.begin() + n, ids.end(), start);
            if (p_fixed)
            {
                surface->m_disks.push_back({p_location[0], p_location[1], p_location[2] + z, radius});
                auto &fixed = surface->m_fixed;
                fixed.insert(fixed.end(), ids.begin(), ids.end());
            }
            std::vector<std::array<double, 2>> xy;
            xy.reserve(ids.size());
            for (int j : ids)
            {
                xy.push_back({points[j][0], points[j][1]});
            }
            // Triangulate the disk with the same planar Delaunay rule as the Python task.
            qhT context{};
            auto *qh = &context;
            qh_zero(qh, stderr);
            char flags[] = "qhull d Qbb Qc Qz Qt Q12";
            int status = qh_new_qhull(qh, 2, xy.size(), xy.front().data(), false, flags, nullptr, stderr);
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
                    Face triangle{};
                    int vertex_index = 0;
                    FOREACHvertex_(facet->vertices)
                    {
                        triangle[vertex_index++] = qh_pointid(qh, vertex->point);
                    }
                    auto a = xy[triangle[0]], b = xy[triangle[1]], c = xy[triangle[2]];
                    bool positive = (b[0] - a[0]) * (c[1] - a[1]) > (b[1] - a[1]) * (c[0] - a[0]);
                    if (positive == (i != 0))
                    {
                        std::swap(triangle[0], triangle[2]);
                    }
                    faces.push_back({ids[triangle[0]], ids[triangle[1]], ids[triangle[2]]});
                }
            }
            qh_freeqhull(qh, !qh_ALL);
            int left, total;
            qh_memfreeshort(qh, &left, &total);
            detail::require(!status, "Cannot triangulate cylinder cap");
        }
        return surface;
    }

    std::vector<Point> CPGEOSurface::evaluate(std::span<const double> p_sites) const
    {
        const auto result = this->m_model->evaluate_reference(p_sites);
        std::vector<Point> points(p_sites.size() / 3);
        if (!points.empty())
        {
            std::memcpy(points.data(), result.m_positions.data(), result.m_positions.size() * sizeof(double));
        }
        return points;
    }

    cpgeo::api::CPGEO CPGEOSurface::load_checkpoint(const Arrays &p_arrays)
    {
        cpgeo::api::SurfaceOptions options;
        auto &group = options.m_constraints;
        const cpgeo::api::MeshView controls{values<double>(p_arrays.at("control_points"), {3}),
                                            values<int32_t>(p_arrays.at("cp_faces"), {3})};
        const auto reference = values<double>(p_arrays.at("reference_nodes"), {3});
        detail::require(reference.size() == controls.m_vertices.size(), "Mismatched CPGEO reference nodes");
        options.m_influence_count = p_arrays.at("knot_influence_num").item<int64_t>();
        if (p_arrays.contains("fixed_control_indices"))
        {
            const auto fixed = values<int32_t>(p_arrays.at("fixed_control_indices"), {});
            group.m_fixed_control_indices.assign(fixed.begin(), fixed.end());
        }
        cpgeo::api::SymmetryMapView map;
        if (p_arrays.contains("symmetry_generators"))
        {
            const auto &direction = p_arrays.at("primary_direction");
            detail::require(direction.numel() == 3, "Invalid CPGEO primary direction");
            const auto generators = values<double>(p_arrays.at("symmetry_generators"), {3, 4});
            group.m_generators.assign(generators.begin(), generators.end());
            group.m_spacing = p_arrays.at("symmetry_spacing").item<double>();
            std::copy_n(direction.data_ptr<double>(), 3, group.m_primary_direction.begin());
            group.m_min_triangle_angle_degrees = p_arrays.at("min_triangle_angle_degrees").item<double>();
            group.m_max_normal_angle_degrees = p_arrays.at("max_normal_angle_degrees").item<double>();
            map.m_relations = values<int32_t>(p_arrays.at("correspondence"), {3});
            map.m_transforms = values<double>(p_arrays.at("transforms"), {3, 4});
            map.m_fixed_count = group.m_fixed_control_indices.size();
        }
        return cpgeo::api::CPGEO(controls, options, reference, map);
    }

    void CPGEOSurface::reinitialize(const std::filesystem::path &p_checkpoint)
    {
        // Restored meshes use the same support-area criterion as subsequent iterations.
        this->m_rebuilt = !this->m_model && p_checkpoint.empty();
        if (!this->m_model)
        {
            if (p_checkpoint.empty())
            {
                cpgeo::api::SurfaceOptions options;
                auto &group = options.m_constraints;
                detail::require(!this->m_initial.m_vertices.empty(),
                                "Initial control mesh already consumed: " + this->m_name);
                options.m_influence_count = std::min(options.m_influence_count, this->m_initial.m_vertices.size() - 1);
                group.m_fixed_control_indices = std::move(this->m_fixed);
                group.m_spacing = this->m_init_size;
                for (const auto &generator : this->m_generators)
                {
                    group.add_generator(generator);
                }
                this->m_model.emplace(
                    cpgeo::api::MeshView{cpgeo_data(this->m_initial.m_vertices), cpgeo_data(this->m_initial.m_faces)},
                    options);
            }
            else
            {
                this->m_model.emplace(load_checkpoint(load_npz(p_checkpoint)));
            }
            this->m_initial = {};
            this->m_fixed = {};
        }
        auto refresh = [&]
        {
            this->m_snapshot = this->m_model->snapshot();
            this->m_evaluated = this->evaluate(this->reference_nodes());
        };
        if (!this->m_rebuilt)
        {
            // Reuse the current knots and positions when the support areas remain balanced.
            refresh();
            const auto &mesh = this->m_snapshot->m_control_mesh;
            std::vector<Point> centers(mesh.m_triangle_count);
            std::vector<double> support(this->m_evaluated.size());
            for (size_t i = 0; i < centers.size(); ++i)
            {
                auto &q = centers[i];
                for (auto vertex : std::span(mesh.m_triangles + 3 * i, 3))
                {
                    for (int k = 0; k < 3; ++k)
                    {
                        q[k] += this->m_snapshot->m_reference_nodes[3 * vertex + k];
                    }
                }
                double length = std::hypot(q[0], q[1], q[2]);
                for (auto &v : q)
                {
                    v /= length;
                }
            }
            const auto map = this->m_model->basis_reference(cpgeo_data(centers));
            for (size_t i = 0; i < centers.size(); ++i)
            {
                const auto *ids = mesh.m_triangles + 3 * i;
                auto a = this->m_evaluated[ids[1]], b = this->m_evaluated[ids[2]];
                for (int k = 0; k < 3; ++k)
                {
                    a[k] -= this->m_evaluated[ids[0]][k];
                    b[k] -= this->m_evaluated[ids[0]][k];
                }
                double area =
                    std::hypot(a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]);
                for (auto j = map->m_query_point_offsets[i]; j < map->m_query_point_offsets[i + 1]; ++j)
                {
                    support[map->m_control_indices[j]] += area;
                }
            }
            auto [lo, hi] = std::minmax_element(support.begin(), support.end());
            this->m_rebuilt = *hi > 5 * *lo;
        }
        if (this->m_rebuilt)
        {
            this->m_model->reconstruct({{this->m_init_size, 4}, true, 0.1});
            refresh();
        }
        const auto mesh = this->m_model->sample_reference_mesh({this->m_init_size, 2});
        this->m_reference.resize(mesh->m_vertex_count);
        this->m_faces.resize(mesh->m_triangle_count);
        std::memcpy(this->m_reference.data(), mesh->m_vertices, this->m_reference.size() * sizeof(Point));
        std::memcpy(this->m_faces.data(), mesh->m_triangles, this->m_faces.size() * sizeof(Face));
        this->m_nodes = this->evaluate(cpgeo_data(this->m_reference));
    }

    CPGEOSurface::Caps CPGEOSurface::cap_nodes() const
    {
        Caps result;
        if (!this->has_caps())
        {
            return result;
        }
        detail::require(this->m_snapshot && this->m_volume_ids.size() == this->m_nodes.size(),
                        "Missing volume node correspondence");
        const auto &state = *this->m_snapshot;
        std::vector<bool> fixed(state.m_control_mesh.m_vertex_count);
        for (const auto index : this->fixed_indices())
        {
            fixed[index] = true;
        }
        Point axis{};
        for (int k = 0; k < 3; ++k)
        {
            axis[k] = this->m_disks[1][k] - this->m_disks[0][k];
        }
        const auto length = std::hypot(axis[0], axis[1], axis[2]);
        for (auto &value : axis)
        {
            value /= length;
        }
        for (size_t i = 0; i < result.size(); ++i)
        {
            const auto &disk = this->m_disks.at(i);
            auto inside = [&](const Point &p_point)
            {
                const double x = p_point[0] - disk[0], y = p_point[1] - disk[1], z = p_point[2] - disk[2];
                const auto axial = x * axis[0] + y * axis[1] + z * axis[2];
                return std::abs(axial) < .5 * std::min(this->m_init_size, length) &&
                       x * x + y * y + z * z - axial * axial <= (disk[3] + .001) * (disk[3] + .001);
            };
            auto &ids = result[i];
            for (size_t j = 0; j < this->m_nodes.size(); ++j)
            {
                if (!inside(this->m_nodes[j]))
                {
                    continue;
                }
                const auto &q = this->m_reference[j];
                double best = -2;
                size_t nearest = 0;
                for (size_t k = 0; k < fixed.size(); ++k)
                {
                    const auto *r = state.m_reference_nodes + 3 * k;
                    double dot = q[0] * r[0] + q[1] * r[1] + q[2] * r[2];
                    if (dot > best)
                    {
                        best = dot;
                        nearest = k;
                    }
                }
                const auto *point = state.m_control_mesh.m_vertices + 3 * nearest;
                if (fixed[nearest] && inside({point[0], point[1], point[2]}))
                {
                    ids.push_back(this->m_volume_ids[j]);
                }
            }
            detail::require(ids.size() >= 3, "Insufficient end cap nodes");
            std::sort(ids.begin(), ids.end());
        }
        return result;
    }

    int64_t CPGEOSurface::control_count() const
    {
        return static_cast<int64_t>(this->m_snapshot->m_control_mesh.m_vertex_count);
    }

    at::Tensor CPGEOSurface::control_points() const
    {
        const auto *points = this->m_snapshot->m_control_mesh.m_vertices;
        return at::from_blob(const_cast<double *>(points), {this->control_count(), 3}, at::kDouble).clone();
    }

    void CPGEOSurface::set_control_points(const at::Tensor &p_points)
    {
        this->m_model->set_control_points(values<double>(p_points.contiguous(), {3}));
    }

    ControlPointSurface::BasisMap CPGEOSurface::grouped_basis(const std::vector<Point> &p_sites, bool p_second,
                                                              const at::Device &p_device) const
    {
        using cpgeo::api::EvaluationOrder;
        const auto basis = this->m_model->basis_reference(cpgeo_data(p_sites),
                                                          p_second ? EvaluationOrder::second : EvaluationOrder::first);
        const auto &offsets = basis->m_query_point_offsets;
        const auto n = static_cast<int64_t>(basis->m_query_count);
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
        std::vector<Basis> stencils;
        stencils.reserve(groups.size());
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
                    id[k][j] = basis->m_control_indices[entry];
                    if (k >= counts[row])
                    {
                        continue;
                    }
                    const int offset = p_second ? 0 : 1;
                    w[offset][k][j] = basis->m_first[2 * entry];
                    w[offset + 1][k][j] = basis->m_first[2 * entry + 1];
                    if (p_second)
                    {
                        w[2][k][j] = basis->m_second[4 * entry];
                        w[3][k][j] = basis->m_second[4 * entry + 1];
                        w[4][k][j] = basis->m_second[4 * entry + 3];
                    }
                    else
                    {
                        w[0][k][j] = basis->m_value[entry];
                    }
                }
            }
            stencils.emplace_back(ids.to(p_device), weights.to(p_device));
            begin = stop;
        }

        return [stencils = std::move(stencils), order = order.argsort()](const at::Tensor &p_controls)
        {
            // Reverse creation order keeps autograd accumulation in the packed group order.
            std::vector<at::Tensor> products;
            products.reserve(stencils.size());
            for (auto it = stencils.rbegin(); it != stencils.rend(); ++it)
            {
                products.push_back((*it)(p_controls));
            }
            std::reverse(products.begin(), products.end());
            return at::cat(products, 0).index_select(0, order);
        };
    }

    at::Tensor CPGEOSurface::node_normals(const at::Tensor &p_controls) const
    {
        const auto field = this->grouped_basis(this->m_reference, false, p_controls.device())(p_controls);
        const auto normals = at::cross(field.select(1, 2), field.select(1, 1), 1);
        return normals / normals.norm(2, 1, true);
    }

    at::Tensor CPGEOSurface::map_design_nodes(const at::Tensor &p_controls) const
    {
        // Using increments preserves the exact archived coordinates, independent of summation order.
        const auto origin = this->control_points();
        detail::require(p_controls.sizes() == origin.sizes(), "Unexpected control layout");
        const auto delta = p_controls - origin;
        const auto map = this->m_model->basis_reference(cpgeo_data(this->m_reference));
        const auto count = static_cast<int64_t>(map->m_nonzero_count);
        std::vector<int64_t> rows(count);
        for (size_t i = 0; i < this->m_reference.size(); ++i)
        {
            std::fill(rows.begin() + map->m_query_point_offsets[i], rows.begin() + map->m_query_point_offsets[i + 1],
                      i);
        }
        auto columns = at::from_blob(const_cast<int32_t *>(map->m_control_indices), {count}, at::kInt).to(at::kLong);
        auto weights = at::from_blob(const_cast<double *>(map->m_value), {count, 1}, at::kDouble).clone();
        auto base = at::from_blob(const_cast<Point *>(this->m_nodes.data()),
                                  {static_cast<int64_t>(this->m_nodes.size()), 3}, at::kDouble);
        return base.index_add(0, at::tensor(rows, at::kLong), delta.index_select(0, columns) * weights);
    }

    void CPGEOSurface::follow(const ControlPointSurface &p_source, const SurfaceRelationConstraint &p_relation)
    {
        const auto &source = static_cast<const CPGEOSurface &>(p_source);
        this->m_initial = {};
        this->m_fixed = {};
        this->m_generators.clear();
        this->m_init_size = source.m_init_size;
        this->m_volume_ids.clear();
        this->m_faces = source.m_faces;
        this->m_rebuilt = source.m_rebuilt;

        // A physical symmetry S in source coordinates acts as P S P^-1 on the follower.
        // Reference knots and the indices of the symmetry orbits are unchanged.
        const auto &state = *source.m_snapshot;
        auto mesh = cpgeo::api::MeshView::from(state.m_control_mesh);
        const auto vertices = p_relation.apply(source.control_points());
        mesh.m_vertices = {vertices.data_ptr<double>(), static_cast<size_t>(vertices.numel())};
        auto map = cpgeo::api::SymmetryMapView::from(state.m_symmetry);
        const auto &original = *state.m_options.m_constraints;
        cpgeo::api::SurfaceOptions options;
        options.m_influence_count = state.m_options.m_influence_count;
        auto &group = options.m_constraints;
        group.m_spacing = original.m_spacing;
        group.m_min_triangle_angle_degrees = original.m_min_triangle_angle_degrees;
        group.m_max_normal_angle_degrees = original.m_max_normal_angle_degrees;
        const auto fixed = source.fixed_indices();
        group.m_fixed_control_indices.assign(fixed.begin(), fixed.end());
        std::ranges::copy(original.m_primary_direction, group.m_primary_direction.begin());
        const auto &pose = p_relation.pose();
        const auto rotation = pose.narrow(1, 0, 3);
        std::vector<double> transforms;
        if (original.m_generator_count)
        {
            const auto translation = pose.select(1, 3);
            auto conjugate = [&](std::span<const double> p_matrices)
            {
                std::vector<double> result(p_matrices.begin(), p_matrices.end());
                auto rows = at::from_blob(result.data(), {int64_t(result.size() / 12), 3, 4}, at::kDouble);
                auto linear = rows.narrow(2, 0, 3);
                auto offset = rows.select(2, 3);
                linear.copy_(rotation.matmul(linear).matmul(rotation.t()));
                offset.copy_(p_relation.apply(offset) - linear.matmul(translation));
                return result;
            };
            group.m_generators = conjugate({original.m_generators, 12 * original.m_generator_count});
            transforms = conjugate(map.m_transforms);
            map.m_transforms = transforms;
        }
        auto direction = at::from_blob(group.m_primary_direction.data(), {3}, at::kDouble);
        direction.copy_(rotation.mv(direction));
        this->m_model.emplace(mesh, options, source.reference_nodes(), map);
        this->m_snapshot = this->m_model->snapshot();
        this->m_reference = source.m_reference;
        this->m_evaluated = this->evaluate(this->reference_nodes());
        this->m_nodes = this->evaluate(cpgeo_data(this->m_reference));
        this->m_disks = source.m_disks;
        if (!this->m_disks.empty())
        {
            auto disks = at::from_blob(this->m_disks.front().data(), {static_cast<int64_t>(this->m_disks.size()), 4},
                                       at::kDouble);
            auto centers = disks.narrow(1, 0, 3);
            centers.copy_(p_relation.apply(centers));
        }
    }

    void CPGEOSurface::save(const std::filesystem::path &p_path) const
    {
        const auto state = this->m_model->snapshot();
        const auto &mesh = state->m_control_mesh;
        const auto &group = *state->m_options.m_constraints;
        const auto &map = state->m_symmetry;
        auto view = []<class T>(const T *data, at::IntArrayRef shape)
        { return at::from_blob(const_cast<T *>(data), shape, c10::CppTypeToScalarType<T>::value); };
        const auto count = int64_t(mesh.m_vertex_count);
        Arrays fields{
            {"control_points", view(mesh.m_vertices, {count, 3})},
            {"cp_faces", view(mesh.m_triangles, {int64_t(mesh.m_triangle_count), 3})},
            {"reference_nodes", view(state->m_reference_nodes, {count, 3})},
            {"knot_influence_num", at::scalar_tensor(int64_t(state->m_options.m_influence_count), at::kLong)}};
        if (group.m_fixed_count)
        {
            fields["fixed_control_indices"] = view(group.m_fixed_control_indices, {int64_t(group.m_fixed_count)});
        }
        if (group.m_generator_count)
        {
            fields["symmetry_generators"] = view(group.m_generators, {int64_t(group.m_generator_count), 3, 4});
            fields["symmetry_spacing"] = at::scalar_tensor(group.m_spacing, at::kDouble);
            fields["primary_direction"] = view(group.m_primary_direction, {3});
            fields["min_triangle_angle_degrees"] = at::scalar_tensor(group.m_min_triangle_angle_degrees, at::kDouble);
            fields["max_normal_angle_degrees"] = at::scalar_tensor(group.m_max_normal_angle_degrees, at::kDouble);
            fields["correspondence"] = view(map.m_relations, {int64_t(map.m_relation_count), 3});
            fields["transforms"] = view(map.m_transforms, {int64_t(map.m_transform_count), 3, 4});
        }
        save_npz(p_path, fields);
    }
}
