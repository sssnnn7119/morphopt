#pragma once

#include <cpgeo.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <span>
#include <vector>

namespace morphopt::detail
{
    /// Recover the two horizontal disks of a pinned CPGEO cylinder from its fixed controls.
    ///
    /// @param[in] p_state Native surface snapshot containing the control mesh and fixed labels.
    /// @return Bottom and head disks (center XYZ, radius), or no disks for a generic fixed region.
    [[nodiscard]] inline std::vector<std::array<double, 4>> cpgeo_caps(const cpgeo_snapshot &p_state)
    {
        const auto *group = p_state.m_options.m_constraints;
        if (!group || !group->m_fixed_count)
        {
            return {};
        }
        std::map<double, std::vector<const double *>> planes;
        for (auto index : std::span(group->m_fixed_control_indices, group->m_fixed_count))
        {
            const auto *point = p_state.m_control_mesh.m_vertices + 3 * index;
            planes[point[2]].push_back(point);
            if (planes.size() > 2)
            {
                return {};
            }
        }
        if (planes.size() != 2)
        {
            return {};
        }
        std::vector<std::array<double, 4>> disks;
        for (const auto &[z, points] : planes)
        {
            // Each concentric ring is uniformly sampled. Even the smallest rim has six controls.
            double x = 0., y = 0.;
            for (const auto *point : points)
            {
                x += point[0];
                y += point[1];
            }
            x /= points.size();
            y /= points.size();
            const auto distance = [&](const double *point) { return std::hypot(point[0] - x, point[1] - y); };
            const double radius = distance(std::ranges::max(points, {}, distance));
            const auto rim = [&](const double *point) { return radius - distance(point) <= 1e-8 * radius; };
            if (radius <= 0. || std::ranges::count_if(points, rim) < 6 ||
                (!disks.empty() && std::hypot(x - disks[0][0], y - disks[0][1]) > 1e-8 * radius))
            {
                return {};
            }
            disks.push_back({x, y, z, radius});
        }
        return disks;
    }
}
