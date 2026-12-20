#include "postprocess/step_export.h"

#include "utils/gmsh.h"
#include "utils/npz_reader.h"
#include "utils/platform.h"
#include "utils/validation.h"

#include <cpgeo.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace morphopt
{
    namespace fs = std::filesystem;

    namespace
    {
        using gmsh::call;

        /// Distinct knot values and their multiplicities on a single parametric axis.
        struct Knots
        {
            std::vector<double> m_values;
            std::vector<int> m_counts;

            explicit Knots(std::span<const double> p_knots)
            {
                for (const auto value : p_knots)
                {
                    detail::require(std::isfinite(value) && (m_values.empty() || value >= m_values.back()),
                                    "Invalid spline knot sequence");
                    if (m_values.empty() || value != m_values.back())
                    {
                        m_values.push_back(value);
                        m_counts.push_back(1);
                    }
                    else
                    {
                        ++m_counts.back();
                    }
                }
                detail::require(m_values.size() >= 2, "Incomplete spline knot sequence");
            }
        };

        /// Construct a periodic BSP cylinder and its two planar end caps.
        /// @param[in] p_data Control net and knot vectors saved by BspSurface.
        /// @return Face tags of the side, bottom and top.
        std::array<int, 3> cylinder(const detail::NumericArrays &p_data)
        {
            const auto size = p_data.at("size").values<int64_t>();
            detail::require(size.size() == 2, "Invalid B-spline dimensions");
            const auto degree = p_data.at("degree").scalar<int64_t>();
            const auto points = p_data.at("control_points").values<double>();
            const auto u = p_data.at("knots_0").values<double>();
            const auto v = p_data.at("knots_1").values<double>();
            const auto rows = size[0], columns = size[1];
            detail::require(degree > 0 && rows > degree && columns > degree &&
                                rows <= std::numeric_limits<int>::max() && columns <= std::numeric_limits<int>::max() &&
                                points.size() == size_t(rows) * columns * 3 && u.size() == size_t(rows + degree + 1) &&
                                v.size() == size_t(columns + 2 * degree + 1),
                            "Inconsistent B-spline checkpoint");
            // OCC extends the periodic knot vector itself outside the base interval.
            const Knots axial(u);
            const Knots angular(v.subspan(degree, columns + 1));
            std::vector<int> tags;
            std::vector<int> temporary;
            tags.reserve(size_t(rows) * (columns + 1));
            temporary.reserve(2 * size_t(rows) * columns);
            // Gmsh expects the axial index to vary fastest.
            for (int64_t j = 0; j < columns; ++j)
            {
                for (int64_t i = 0; i < rows; ++i)
                {
                    const auto xyz = points.data() + 3 * (i * columns + j);
                    detail::require(std::isfinite(xyz[0]) && std::isfinite(xyz[1]) && std::isfinite(xyz[2]),
                                    "Invalid spline pole coordinates");
                    const auto tag = call(gmshModelOccAddPoint, xyz[0], xyz[1], xyz[2], 0., -1);
                    tags.push_back(tag);
                    temporary.insert(temporary.end(), {0, tag});
                }
            }
            // Repeat the first axial row to close the periodic seam.
            for (int64_t i = 0; i < rows; ++i)
            {
                tags.push_back(tags[i]);
            }
            const auto side =
                call(gmshModelOccAddBSplineSurface, tags.data(), tags.size(), int(rows), -1, int(degree), int(degree),
                     nullptr, 0, axial.m_values.data(), axial.m_values.size(), angular.m_values.data(),
                     angular.m_values.size(), axial.m_counts.data(), axial.m_counts.size(), angular.m_counts.data(),
                     angular.m_counts.size(), nullptr, 0, 0);
            const auto cap = [&](int64_t end)
            {
                std::vector<int> ring;
                ring.reserve(columns + 1);
                for (int64_t j = 0; j <= columns; ++j)
                {
                    ring.push_back(tags[j * rows + end]);
                }
                const int edge = call(gmshModelOccAddBSpline, ring.data(), ring.size(), -1, int(degree), nullptr, 0,
                                      angular.m_values.data(), angular.m_values.size(), angular.m_counts.data(),
                                      angular.m_counts.size());
                const int loop = call(gmshModelOccAddCurveLoop, &edge, 1, -1);
                return call(gmshModelOccAddPlaneSurface, &loop, 1, -1);
            };
            const std::array faces{side, cap(0), cap(rows - 1)};
            call(gmshModelOccRemove, temporary.data(), temporary.size(), 0);
            return faces;
        }
    }

    void export_step(const fs::path &p_input, const fs::path &p_output)
    {
        detail::require(!fs::exists(p_output) || !fs::equivalent(p_input, p_output),
                        "A STEP file cannot overwrite the source archive");
        if (p_input.extension() == ".cpgeo")
        {
            cpgeo::api::CPGEO::load(p_input).export_step(p_output);
            return;
        }
        detail::require(p_input.extension() == ".npz", "Expected a CPGEO (.cpgeo) or BSP (.npz) surface");
        const gmsh::Session session;
        call(gmshOptionSetNumber, "General.Terminal", 0.);
        call(gmshModelAdd, "MorphOpt");
        const auto faces = cylinder(detail::read_npz(p_input));
        const int shell = call(gmshModelOccAddSurfaceLoop, faces.data(), faces.size(), -1, 1);
        const int solid = call(gmshModelOccAddVolume, &shell, 1, -1);
        double volume = 0.;
        call(gmshModelOccGetMass, 3, solid, &volume);
        detail::require(std::isfinite(volume) && volume > 0., "The fitted shell does not enclose a positive volume");

        // Sewing creates replacement faces. Remove the original collection before writing the solid.
        std::vector<int> originals;
        for (const auto face : faces)
        {
            originals.insert(originals.end(), {2, face});
        }
        call(gmshModelOccRemove, originals.data(), originals.size(), 1);
        call(gmshModelOccSynchronize);

        // A positive mass alone does not guarantee closure. All sewn face boundaries must cancel.
        const auto boundary = [](std::span<const int> entities)
        {
            int *tags = nullptr;
            size_t count = 0;
            call(gmshModelGetBoundary, entities.data(), entities.size(), &tags, &count, 1, 0, 0);
            std::vector<int> result;
            if (count)
            {
                result.assign(tags, tags + count);
            }
            gmshFree(tags);
            return result;
        };
        const int entity[] = {3, solid};
        const auto sewn = boundary(entity);
        detail::require(!sewn.empty() && boundary(sewn).empty(), "The fitted STEP shell has open edges");

        auto temp = p_output;
        temp += "." + std::to_string(std::random_device{}()) + ".step";
        try
        {
            call(gmshWrite, detail::utf8(temp).c_str());
            detail::require(fs::file_size(temp) > 0, "Empty STEP file");
            fs::rename(temp, p_output);
        }
        catch (...)
        {
            std::error_code error;
            fs::remove(temp, error);
            throw;
        }
    }
}
