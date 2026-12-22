#include "utils/simp_field.h"

#include "utils/npz_reader.h"
#include "utils/platform.h"
#include "utils/validation.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace morphopt::detail
{
    SimpField read_simp_field(const std::filesystem::path &p_path)
    {
        const auto archive = read_npz(p_path);
        require(archive.contains("bsp_size") && archive.contains("bounding_box") && archive.contains("degree") &&
                    archive.contains("cps"),
                "Expected a SIMP field archive: " + utf8(p_path));
        const auto size = archive.at("bsp_size").values<int64_t>();
        const auto bounds = archive.at("bounding_box").values<double>();
        const auto degree = archive.at("degree").scalar<int64_t>();
        require(size.size() == 3 && bounds.size() == 6 && degree > 0 && degree < std::numeric_limits<int>::max(),
                "Invalid SIMP field grid");

        SimpField field;
        std::copy(bounds.begin(), bounds.end(), field.m_bounds.begin());
        std::copy(size.begin(), size.end(), field.m_size.begin());
        field.m_degree = static_cast<int>(degree);
        const auto &data = archive.at("cps");
        if (data.m_type == "<f2")
        {
            // SIMP checkpoints use IEEE binary16, including signed zeros and subnormals.
            const auto packed = data.values<uint16_t>();
            field.m_controls.reserve(packed.size());
            for (const auto bits : packed)
            {
                const int exponent = (bits >> 10) & 31;
                require(exponent < 31, "Non-finite SIMP control");
                const auto mantissa = (bits & 1023) + (exponent ? 1024 : 0);
                field.m_controls.push_back(
                    std::ldexp((bits & 0x8000) ? -mantissa : mantissa, std::max(1, exponent) - 25));
            }
        }
        else
        {
            const auto controls = data.values<double>();
            require(std::all_of(controls.begin(), controls.end(), [](double value) { return std::isfinite(value); }),
                    "Non-finite SIMP control");
            field.m_controls.assign(controls.begin(), controls.end());
        }

        // Divide out each axis to check the control count without overflowing a product.
        int64_t remaining = field.m_controls.size();
        for (int d = 0; d < 3; ++d)
        {
            const auto lo = bounds[2 * d], hi = bounds[2 * d + 1];
            require(std::isfinite(lo) && std::isfinite(hi) && lo < hi && size[d] > degree && remaining % size[d] == 0,
                    "Invalid SIMP field grid");
            remaining /= size[d];
        }
        require(remaining == 1, "Incorrect number of SIMP controls");
        return field;
    }
}
