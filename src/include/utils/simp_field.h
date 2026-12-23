#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace morphopt::detail
{
    /// SIMP design field without a material law or a tensor runtime.
    struct SimpField
    {
        std::array<double, 6> m_bounds; ///< Cartesian bounds in x, y, z order.
        std::array<int64_t, 3> m_size;  ///< Control counts along x, y, z.
        int m_degree;                   ///< Common spline degree.
        std::vector<double> m_controls; ///< Raw control logits, with z varying fastest.
    };

    /// Read and validate the grid and control logits of a SIMP material checkpoint.
    ///
    /// @param[in] p_path Source NPZ file.
    /// @return Field in the saved coordinate system.
    [[nodiscard]] SimpField read_simp_field(const std::filesystem::path &p_path);
}
