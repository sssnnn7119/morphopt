#pragma once

#include "utils/npz_reader.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace morphopt::detail
{
    /// Initial control net in the same axial row order as BspSurface::save.
    struct BspArchive
    {
        int m_rows;
        int m_columns;
        int m_degree;
        std::vector<double> m_controls; ///< Packed XYZ positions without a duplicated seam.
    };

    /// Return the clamped axial and periodic circumferential knots used by the analytic BSP basis.
    [[nodiscard]] inline std::pair<std::vector<double>, std::vector<double>> uniform_bsp_knots(int p_rows,
                                                                                               int p_columns,
                                                                                               int p_degree)
    {
        require(p_degree > 0 && p_rows > p_degree && p_columns > p_degree, "Invalid B-spline dimensions");
        std::vector<double> axial(p_rows + p_degree + 1), angular(p_columns + 2 * p_degree + 1);
        for (int i = -p_degree; i <= p_rows; ++i)
        {
            axial[i + p_degree] = std::clamp(double(i) / (p_rows - p_degree), 0., 1.);
        }
        for (int j = -p_degree; j <= p_columns + p_degree; ++j)
        {
            angular[j + p_degree] = double(j) / p_columns;
        }
        return {std::move(axial), std::move(angular)};
    }

    /// Read a control net for preview or optimization. A different basis would change the imported geometry.
    ///
    /// @param[in] p_path B-spline surface NPZ file.
    /// @return Grid dimensions, common degree and the archived control positions.
    [[nodiscard]] inline BspArchive read_bsp_archive(const std::filesystem::path &p_path)
    {
        const auto state = read_npz(p_path);
        require(state.contains("control_points") && state.contains("size") && state.contains("degree") &&
                    state.contains("knots_0") && state.contains("knots_1"),
                "Expected a BSP surface archive with control points, size, degree and knots");
        const auto size = state.at("size").values<int64_t>();
        const auto degree = state.at("degree").scalar<int64_t>();
        const auto controls = state.at("control_points").values<double>();
        require(size.size() == 2 && degree > 0 && size[0] > degree && size[1] > degree && std::in_range<int>(size[0]) &&
                    std::in_range<int>(size[1]) && size[0] * size[1] == int64_t(controls.size() / 3) &&
                    controls.size() % 3 == 0 &&
                    std::ranges::all_of(controls, [](double value) { return std::isfinite(value); }),
                "Invalid BSP control net");
        const int rows = int(size[0]), columns = int(size[1]);
        const auto [axial, angular] = uniform_bsp_knots(rows, columns, int(degree));
        const auto same = [](double a, double b) { return std::abs(a - b) < 1.e-12; };
        require(std::ranges::equal(state.at("knots_0").values<double>(), axial, same) &&
                    std::ranges::equal(state.at("knots_1").values<double>(), angular, same),
                "BSP surfaces require uniform clamped axial knots and periodic circumferential knots");
        return {rows, columns, int(degree), {controls.begin(), controls.end()}};
    }
}
