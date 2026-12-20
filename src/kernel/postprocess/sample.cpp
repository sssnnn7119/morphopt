#include "postprocess/sample.h"

#include "postprocess/snapshots.h"
#include "utils/bsp_basis.h"
#include "utils/npz_reader.h"
#include "utils/validation.h"

#include <cpgeo.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>

namespace morphopt
{
    using detail::require;
    namespace fs = std::filesystem;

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
            output.save(p_output);
            return;
        }

        // A density image samples the physical material law on the original grid.
        // A voxel surface thresholds the unpenalized fraction at the centers of a new grid.
        const auto archive = detail::read_npz(checkpoint);
        const auto &data = archive.at("cps");
        std::vector<double> decoded;
        if (data.m_type == "<f2")
        {
            // SIMP checkpoints use IEEE binary16, including signed zeros and subnormals.
            const auto packed = data.values<uint16_t>();
            decoded.reserve(packed.size());
            for (const auto bits : packed)
            {
                const int exponent = (bits >> 10) & 31;
                require(exponent < 31, "Non-finite SIMP control");
                const auto mantissa = (bits & 1023) + (exponent ? 1024 : 0);
                decoded.push_back(std::ldexp((bits & 0x8000) ? -mantissa : mantissa, std::max(1, exponent) - 25));
            }
        }
        const auto cp = data.m_type == "<f2" ? std::span<const double>(decoded) : data.values<double>();
        const auto size = archive.at("bsp_size").values<int64_t>();
        const auto bounds = archive.at("bounding_box").values<double>();
        const auto degree = archive.at("degree").scalar<int64_t>();
        require(size.size() == 3 && bounds.size() == 6 && degree >= 0 && degree < int64_t(cp.size()) &&
                    degree < std::numeric_limits<int>::max(),
                "Invalid SIMP checkpoint");
        const bool voxels = p_request.contains("voxel_size");
        const auto voxel = p_request.value("voxel_size", 1.);
        const auto minimum = p_request.value("simp_ratio_min", 0.);
        const auto penalty = p_request.value("materialpenalty", 0.);
        const auto full = p_request.value("density_max", 1.);
        require(voxel > 0 && penalty >= 0 && minimum >= 0 && minimum <= 1, "Invalid material sampling parameters");
        int32_t dimensions[3];
        std::array<std::vector<BspBasis>, 3> axes;
        int64_t remaining = cp.size(), total = 1;
        for (int d = 0; d < 3; ++d)
        {
            const double lo = bounds[2 * d], hi = bounds[2 * d + 1];
            require(lo < hi && size[d] > degree && remaining % size[d] == 0, "Invalid B-spline control grid");
            remaining /= size[d];
            const double n = voxels ? std::ceil((hi - lo) / voxel) : p_request.at("shape").at(d).get<int>();
            require(n > 0 && n <= std::numeric_limits<int32_t>::max() - 1 &&
                        total <= std::numeric_limits<int32_t>::max() / n,
                    "Invalid volume size");
            dimensions[d] = int32_t(n);
            total *= dimensions[d];
        }
        require(remaining == 1, "Incorrect number of SIMP controls");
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

        std::ofstream output;
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(p_output, std::ios::binary);
        output.write(reinterpret_cast<const char *>(dimensions), sizeof(dimensions));
        output.write(reinterpret_cast<const char *>(bounds.data()), 6 * sizeof(double));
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
                output.write(reinterpret_cast<const char *>(row.data()), row.size() * sizeof(double));
            }
        }
        output.close();
    }
}
