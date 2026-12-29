#include "postprocess/sample.h"

#include "postprocess/snapshots.h"
#include "utils/bsp_basis.h"
#include "utils/simp_field.h"
#include "utils/validation.h"

#include <cpgeo.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <unordered_map>
#include <iomanip>

namespace morphopt
{
    using detail::require;
    namespace fs = std::filesystem;

    namespace
    {
        /// Emit only exposed voxel faces. Adjacent faces share the same indexed grid vertices.
        void write_voxels(const fs::path &path, const std::vector<bool> &occupied, const int32_t *n,
                          const std::array<double, 6> &bounds)
        {
            require(std::ranges::find(occupied, true) != occupied.end(), "No voxel exceeds the density threshold");
            std::ofstream out;
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out.open(path);
            out << std::setprecision(17);
            std::unordered_map<int64_t, size_t> ids;
            const auto vertex = [&](const std::array<int, 3> &p)
            {
                const auto key = (int64_t(p[2]) * (n[1] + 1) + p[1]) * (n[0] + 1) + p[0];
                const auto [it, fresh] = ids.emplace(key, ids.size() + 1);
                if (fresh)
                {
                    out << "v";
                    for (int d = 0; d < 3; ++d)
                    {
                        out << ' ' << std::lerp(bounds[2 * d], bounds[2 * d + 1], double(p[d]) / n[d]);
                    }
                    out << '\n';
                }
                return it->second;
            };
            const std::array stride = {1, n[0], n[0] * n[1]};
            for (int idx = 0; idx < int(occupied.size()); ++idx)
            {
                if (!occupied[idx])
                {
                    continue;
                }
                std::array cell = {idx % n[0], idx / n[0] % n[1], idx / stride[2]};
                for (int d = 0; d < 3; ++d)
                {
                    for (int sign : {-1, 1})
                    {
                        if (cell[d] + sign >= 0 && cell[d] + sign < n[d] && occupied[idx + sign * stride[d]])
                        {
                            continue;
                        }
                        auto p = cell;
                        if (sign > 0)
                        {
                            ++p[d];
                        }
                        auto u = (d + 1) % 3, v = (d + 2) % 3;
                        if (sign < 0)
                        {
                            std::swap(u, v);
                        }
                        auto a = vertex(p);
                        ++p[u];
                        auto b = vertex(p);
                        ++p[v];
                        auto c = vertex(p);
                        --p[u];
                        auto e = vertex(p);
                        out << "f " << a << ' ' << b << ' ' << c << ' ' << e << '\n';
                    }
                }
            }
            out.close();
        }

        void write_stl(const fs::path &path, const ContourMesh &mesh)
        {
            std::ofstream out;
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out.open(path, std::ios::binary);
            const auto write = [&](const auto &value)
            { out.write(reinterpret_cast<const char *>(&value), sizeof(value)); };
            write(std::array<char, 80>{});
            write(uint32_t(mesh.m_triangles.size() / 3));
            for (size_t j = 0; j < mesh.m_triangles.size(); j += 3)
            {
                float t[3][3];
                for (int v = 0; v < 3; ++v)
                {
                    for (int d = 0; d < 3; ++d)
                    {
                        t[v][d] = float(mesh.m_points[3 * mesh.m_triangles[j + v] + d]);
                    }
                }
                std::array<float, 3> normal;
                for (int d = 0; d < 3; ++d)
                {
                    const int u = (d + 1) % 3, v = (d + 2) % 3;
                    normal[d] = (t[1][u] - t[0][u]) * (t[2][v] - t[0][v]) - (t[1][v] - t[0][v]) * (t[2][u] - t[0][u]);
                }
                if (auto length = std::hypot(normal[0], normal[1], normal[2]); length > 0)
                {
                    for (auto &x : normal)
                    {
                        x /= length;
                    }
                }
                write(normal);
                write(t);
                write(uint16_t{0});
            }
            out.close();
        }
    }

    void sample(const Json &p_request, const std::filesystem::path &p_output)
    {
        const auto checkpoint = p_request.at("checkpoint").get<fs::path>();
        if (p_request.contains("seed_size"))
        {
            const auto spacing = p_request.at("seed_size").get<double>();
            require(spacing > 0, "Surface spacing must be positive");
            const auto mesh = cpgeo::api::CPGEO::load(checkpoint).sample_mesh({spacing, 2});
            ContourMesh output;
            output.m_points.assign(mesh->m_vertices, mesh->m_vertices + 3 * mesh->m_vertex_count);
            output.m_displacements.resize(output.m_points.size());
            output.m_triangles.assign(mesh->m_triangles, mesh->m_triangles + 3 * mesh->m_triangle_count);
            if (p_output.extension() == ".stl")
            {
                write_stl(p_output, output);
            }
            else
            {
                output.save(p_output);
            }
            return;
        }

        // A density image samples the physical material law on the original grid.
        // A voxel surface thresholds the unpenalized fraction at the centers of a new grid.
        const auto [bounds, size, degree, cp] = detail::read_simp_field(checkpoint);
        const bool voxels = p_request.contains("voxel_size");
        const auto voxel = p_request.value("voxel_size", 1.);
        const auto minimum = p_request.value("simp_ratio_min", 0.);
        const auto penalty = p_request.value("materialpenalty", 0.);
        const auto full = p_request.value("density_max", 1.);
        require(voxel > 0 && penalty >= 0 && minimum >= 0 && minimum <= 1, "Invalid material sampling parameters");
        int32_t dimensions[3];
        std::array<std::vector<BspBasis>, 3> axes;
        int64_t total = 1;
        for (int d = 0; d < 3; ++d)
        {
            const double lo = bounds[2 * d], hi = bounds[2 * d + 1];
            const double n = voxels ? std::ceil((hi - lo) / voxel) : p_request.at("shape").at(d).get<int>();
            require(n > 0 && n <= std::numeric_limits<int32_t>::max() - 1 &&
                        total <= std::numeric_limits<int32_t>::max() / n,
                    "Invalid volume size");
            dimensions[d] = int32_t(n);
            total *= dimensions[d];
        }
        for (int d = 0; d < 3; ++d)
        {
            const double lo = bounds[2 * d], hi = bounds[2 * d + 1];
            const auto spacing = voxels ? (hi - lo) / dimensions[d] : p_request.at("spacing").at(d).get<double>();
            const auto origin = voxels ? lo + spacing / 2 : p_request.at("origin").at(d).get<double>();
            axes[d].resize(dimensions[d]);
            for (int i = 0; i < dimensions[d]; ++i)
            {
                axes[d][i].evaluate(std::clamp(origin + i * spacing, lo, hi), lo, hi, size[d], degree);
            }
        }

        const bool obj = voxels && p_output.extension() == ".obj";
        const double threshold = p_request.value("threshold", .5);
        require(threshold >= 0 && threshold <= 1, "Threshold must lie between 0 and 1");
        std::vector<bool> occupied;
        if (obj)
        {
            occupied.reserve(total);
        }
        std::ofstream output;
        if (!obj)
        {
            output.exceptions(std::ios::badbit | std::ios::failbit);
            output.open(p_output, std::ios::binary);
            output.write(reinterpret_cast<const char *>(dimensions), sizeof(dimensions));
            output.write(reinterpret_cast<const char *>(bounds.data()), 6 * sizeof(double));
        }
        std::vector<double> row(dimensions[0]);
        for (const auto &z : axes[2])
        {
            for (const auto &y : axes[1])
            {
                for (size_t ix = 0; ix < row.size(); ++ix)
                {
                    const auto &x = axes[0][ix];
                    double field = 0;
                    for (int i = 0; i <= degree; ++i)
                    {
                        for (int j = 0; j <= degree; ++j)
                        {
                            const auto start = ((x.m_first + i) * size[1] + y.m_first + j) * size[2] + z.m_first;
                            double line = 0;
                            for (int k = 0; k <= degree; ++k)
                            {
                                line += z.m_values[k] * cp[start + k];
                            }
                            field += x.m_values[i] * y.m_values[j] * line;
                        }
                    }
                    const auto ratio = 1. / (1. + std::exp(-field));
                    row[ix] = voxels ? ratio : full * (minimum + (1 - minimum) * ratio / (1 + penalty * (1 - ratio)));
                }
                if (obj)
                {
                    for (auto x : row)
                    {
                        occupied.push_back(x > threshold);
                    }
                }
                else
                {
                    output.write(reinterpret_cast<const char *>(row.data()), row.size() * sizeof(double));
                }
            }
        }
        if (obj)
        {
            write_voxels(p_output, occupied, dimensions, bounds);
        }
        else
        {
            output.close();
        }
    }
}
