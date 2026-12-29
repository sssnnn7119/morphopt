#include "shapeopt/surfaces/cpgeo_surface.h"

#include "shapeopt/surfaces/base_constraints.h"
#include "utils/cpgeo_caps.h"
#include "utils/gmsh.h"
#include "utils/validation.h"

#include <ATen/ATen.h>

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

    std::unique_ptr<CPGEOSurface> CPGEOSurface::initialize_from_file(const std::string &p_name, bool p_updatable,
                                                                     const std::filesystem::path &p_path,
                                                                     double p_seed_size)
    {
        return std::unique_ptr<CPGEOSurface>(new CPGEOSurface(p_name, p_updatable, p_path, p_seed_size));
    }

    CPGEOSurface::CPGEOSurface(const std::string &p_name, bool p_updatable, const std::filesystem::path &p_path,
                               double p_seed_size)
        : ControlPointSurface(p_name, p_updatable, p_seed_size)
    {
        detail::require(p_seed_size > 0, "CPGEO sampling spacing must be positive");
        this->m_model.emplace(cpgeo::api::CPGEO::load(p_path));
        this->m_snapshot = this->m_model->snapshot();
        this->m_disks = detail::cpgeo_caps(*this->m_snapshot);
    }

    std::unique_ptr<CPGEOSurface> CPGEOSurface::initialize_sphere(const std::string &p_name, bool p_updatable,
                                                                  double p_radius, double p_seed,
                                                                  std::array<double, 3> p_location)
    {
        return std::unique_ptr<CPGEOSurface>(new CPGEOSurface(p_name, p_updatable, p_radius, p_seed, p_location));
    }

    CPGEOSurface::CPGEOSurface(const std::string &p_name, bool p_updatable, double p_radius, double p_seed,
                               std::array<double, 3> p_location)
        : ControlPointSurface(p_name, p_updatable, p_seed)
    {
        detail::require(p_radius > 0 && p_seed > 0, "Invalid sphere dimensions");
        // Use the Python Fibonacci lattice and triangulate in the unit sphere frame.
        const auto count = std::floor(4 * std::numbers::pi * p_radius * p_radius / (p_seed * p_seed));
        detail::require(count >= 4 && count <= std::numeric_limits<int32_t>::max(),
                        "Invalid sphere control count for radius and seed size");
        auto &points = this->m_initial.m_vertices;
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
        auto &faces = this->m_initial.m_faces;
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
    }

    std::unique_ptr<CPGEOSurface> CPGEOSurface::initialize_cylinder(const std::string &p_name, bool p_updatable,
                                                                    double p_radius, double p_length, double p_seed,
                                                                    std::array<double, 3> p_location,
                                                                    double p_perturbation, bool p_fixed)
    {
        return std::unique_ptr<CPGEOSurface>(
            new CPGEOSurface(p_name, p_updatable, p_radius, p_length, p_seed, p_location, p_perturbation, p_fixed));
    }

    CPGEOSurface::CPGEOSurface(const std::string &p_name, bool p_updatable, double p_radius, double p_length,
                               double p_seed, std::array<double, 3> p_location, double p_perturbation, bool p_fixed)
        : ControlPointSurface(p_name, p_updatable, p_seed)
    {
        detail::require(p_radius > 0 && p_length > 0 && p_seed > 0, "Invalid cylinder dimensions");
        const double cap = p_fixed ? 0. : p_radius;
        const double barrel = p_length - 2 * cap;
        detail::require(barrel >= 0., "A cylinder with hemispherical ends requires length >= 2 * r0. "
                                      "Increase the length or reduce the radius.");
        // Keep enough samples on each hemisphere for reconstruction after symmetry reduction.
        if (!p_fixed)
        {
            p_seed = std::min(p_seed, p_radius / 3.);
            this->m_init_size = p_seed;
        }
        const double tau = 2 * std::numbers::pi;
        const int rings = std::max(1, int(std::nearbyint(p_radius / p_seed)));
        const int n = 6 * rings;
        // Round caps use meridian arc length. A sphere or a sub-spacing barrel shares one waist ring.
        const int cap_rings = p_fixed ? rings : int(std::nearbyint(.5 * std::numbers::pi * cap / p_seed));
        const int layers = std::max(p_fixed ? 1 : 0, int(std::nearbyint(barrel / p_seed)));
        auto &points = this->m_initial.m_vertices;
        auto &faces = this->m_initial.m_faces;
        const auto point_count = size_t(n) * (layers + 1 + cap_rings) + 2;
        points.reserve(point_count);
        faces.reserve(2 * point_count - 4);
        auto ring = [&](double p_z, double p_r, int p_count)
        {
            for (int j = 0; j < p_count; ++j)
            {
                // Center sites in their angular intervals. Points on the cut
                // planes are discarded when CPGEO stitches symmetry chambers.
                const double angle = -tau * (j + 0.5) / p_count;
                points.push_back({p_location[0] + p_r * std::cos(angle), p_location[1] + p_r * std::sin(angle),
                                  p_location[2] + p_z});
            }
        };
        const auto radius_at = [&](double z)
        {
            double radius = p_radius;
            if (p_perturbation > 0)
            {
                // Fade both the wave and its slope to zero at the equators.
                const double t = p_fixed ? 1. : std::clamp((std::min(z, p_length - z) - cap) / p_radius, 0., 1.);
                const double amplitude = .04 * t * t * (3 - 2 * t);
                radius *= 1 + amplitude * std::cos(2 * (z / p_length) * std::numbers::pi * (p_length / p_perturbation));
            }
            return radius;
        };
        for (int i = 0; i <= layers; ++i)
        {
            const double z = layers ? cap + barrel * i / layers : p_length / 2;
            ring(z, layers ? radius_at(z) : p_radius, n);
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
        const gmsh::Session session;
        for (bool top : {false, true})
        {
            const double z = top ? p_length - cap : cap;
            const double radius = p_fixed ? radius_at(z) : p_radius;
            const int start = points.size();
            ring(top ? p_length : 0., 0., 1);
            for (int k = 1; k < cap_rings; ++k)
            {
                if (p_fixed)
                {
                    ring(z, radius * k / rings, 6 * k);
                }
                else
                {
                    const double angle = .5 * std::numbers::pi * k / cap_rings;
                    const double fraction = std::sin(angle);
                    ring(z + (top ? cap : -cap) * std::cos(angle), radius * fraction, int(std::lround(n * fraction)));
                }
            }
            std::vector<int> ids(n + points.size() - start);
            std::iota(ids.begin(), ids.begin() + n, top ? layers * n : 0);
            std::iota(ids.begin() + n, ids.end(), start);
            if (p_fixed)
            {
                this->m_disks.push_back({p_location[0], p_location[1], p_location[2] + z, radius});
                auto &fixed = this->m_fixed;
                fixed.insert(fixed.end(), ids.begin(), ids.end());
            }
            std::vector<double> xy;
            xy.reserve(2 * ids.size());
            for (int j : ids)
            {
                const auto &point = points[j];
                if (p_fixed)
                {
                    xy.insert(xy.end(), {point[0], point[1]});
                }
                else
                {
                    // Stereographic projection avoids flattening triangles next to the shared equator.
                    const double height = j < start ? 0. : std::abs(point[2] - (p_location[2] + z));
                    const double scale = radius + height;
                    xy.insert(xy.end(), {(point[0] - p_location[0]) / scale, (point[1] - p_location[1]) / scale});
                }
            }
            gmsh::Buffer<size_t> triangles;
            gmsh::call(gmshAlgorithmTriangulate, xy.data(), xy.size(), &triangles.data, &triangles.size, nullptr, 0);
            // A triangulated disk with n rim vertices has 2V - n - 2 faces.
            detail::require(triangles.size == 3 * (2 * ids.size() - n - 2), "Incomplete cylinder cap mesh");
            for (size_t k = 0; k < triangles.size; k += 3)
            {
                Face triangle{};
                for (size_t j = 0; j < 3; ++j)
                {
                    // Gmsh indexes the cap points from one, including the shared rim.
                    triangle[j] = ids.at(triangles.data[k + j] - 1);
                }
                const auto &a = points[triangle[0]];
                const auto &b = points[triangle[1]];
                const auto &c = points[triangle[2]];
                const double area2 = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
                detail::require(area2 != 0, "Degenerate cylinder cap triangle");
                if ((area2 > 0) == top)
                {
                    std::swap(triangle[0], triangle[2]);
                }
                faces.push_back(triangle);
            }
        }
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

    void CPGEOSurface::reinitialize(const std::filesystem::path &p_checkpoint, double)
    {
        // Only generated initial meshes need fitting. File inputs already contain the fitted design.
        const bool initial = this->m_nodes.empty() && p_checkpoint.empty();
        this->m_rebuilt = initial && !this->m_model;
        if (initial)
        {
            cpgeo::api::SurfaceOptions options;
            auto &group = options.m_constraints;
            group.m_spacing = this->m_init_size;
            for (const auto &generator : this->m_generators)
            {
                group.add_generator(generator);
            }
            if (!this->m_model)
            {
                options.m_influence_count = std::min(options.m_influence_count, this->m_initial.m_vertices.size() - 1);
                group.m_fixed_control_indices = std::move(this->m_fixed);
                this->m_model.emplace(
                    cpgeo::api::MeshView{cpgeo_data(this->m_initial.m_vertices), cpgeo_data(this->m_initial.m_faces)},
                    options);
                this->m_initial = {};
            }
            else if (!this->m_generators.empty())
            {
                // Reapplying a stored group would stitch the symmetry seams a second time.
                const auto &saved = *this->m_snapshot->m_options.m_constraints;
                if (saved.m_generator_count)
                {
                    detail::require(std::ranges::equal(group.m_generators,
                                                       std::span(saved.m_generators, 12 * saved.m_generator_count)),
                                    "CPGEO symmetry differs from the group in the initial file: " + this->m_name);
                }
                else
                {
                    this->m_model->symmetry_apply(group);
                }
            }
        }
        else if (this->m_nodes.empty())
        {
            this->m_model.emplace(cpgeo::api::CPGEO::load(p_checkpoint));
            this->m_initial = {};
            this->m_fixed = {};
        }
        if (!this->m_rebuilt)
        {
            this->refresh_control_mesh();
        }
        if (!initial)
        {
            // Restored meshes use the same support-area criterion as subsequent iterations.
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
            this->reconstruct();
        }
        else
        {
            this->sample_boundary();
        }
    }

    void CPGEOSurface::refresh_control_mesh()
    {
        this->m_snapshot = this->m_model->snapshot();
        this->m_evaluated = this->evaluate(this->reference_nodes());
    }

    void CPGEOSurface::reconstruct()
    {
        this->m_model->reconstruct({{this->m_init_size, 4}, true, 0.1});
        this->m_rebuilt = true;
        this->refresh_control_mesh();
        this->sample_boundary();
    }

    void CPGEOSurface::sample_boundary()
    {
        const auto mesh = this->m_model->sample_reference_mesh({this->m_init_size, 2});
        this->m_volume_ids.clear();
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
        this->refresh_control_mesh();
        this->m_reference = source.m_reference;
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
}
