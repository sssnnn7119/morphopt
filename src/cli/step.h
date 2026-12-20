#pragma once

#include <filesystem>

namespace morphopt
{
    /// Sew an archived BSP cylinder or fitted CPGEO patch network into a STEP solid.
    ///
    /// @param[in] p_input Surface NPZ checkpoint saved by the optimizer.
    /// @param[in] p_output Destination STEP file in model millimetres.
    /// @throws std::runtime_error If the CAD runtime or output file is unavailable.
    void export_step(const std::filesystem::path &p_input, const std::filesystem::path &p_output);
}
