#include "shapeopt/surfaces/cpgeo_surface.h"

#include <libqhull_r/qhull_ra.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>

namespace morphopt
{
    void check_cpgeo(cpgeo_status p_status, const char *p_operation)
    {
        detail::require(p_status == CPGEO_OK,
                        std::string("CPGEO ") + p_operation + " failed (" + std::to_string(p_status) + ")");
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
        auto &points = surface->m_initial.m_points;
        points.resize(static_cast<size_t>(count));
        for (size_t i = 0; i < points.size(); ++i)
        {
            const double index = i + .5;
            const auto phi = std::acos(1 - 2 * index / count) + 1e-9;
            const auto theta = std::numbers::pi * (1 + std::sqrt(5.)) * index;
            points[i] = {-std::cos(theta) * std::sin(phi), std::sin(theta) * std::sin(phi), std::cos(phi)};
        }
        const cpgeo_mesh *value = nullptr;
        check_cpgeo(cpgeo_triangulate_reference(points.front().data(), points.size(), &value), "triangulate sphere");
        std::unique_ptr<const cpgeo_mesh, decltype(&cpgeo_mesh_destroy)> mesh(value, cpgeo_mesh_destroy);
        // Reference triangles wind outward. Control meshes use the opposite winding.
        auto &faces = surface->m_initial.m_faces;
        faces.resize(mesh->m_triangle_count);
        for (size_t i = 0; i < faces.size(); ++i)
        {
            const auto *face = mesh->m_triangles + 3 * i;
            faces[i] = {face[2], face[1], face[0]};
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
        auto &points = surface->m_initial.m_points;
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
                surface->m_initial.m_disks.push_back({p_location[0], p_location[1], p_location[2] + z, radius});
                auto &fixed = surface->m_initial.m_fixed;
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
}
