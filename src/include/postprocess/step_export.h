#pragma once

#include <filesystem>

namespace morphopt
{
    /// Export a CPGEO model or a periodic BSP cylinder as a STEP solid.
    ///
    /// @param[in] p_input CPGEO model (.cpgeo) or BSP checkpoint (.npz).
    /// @param[in] p_output Destination STEP file in model millimetres.
    /// @throws std::runtime_error If the CAD runtime or output file is unavailable.
    void export_step(const std::filesystem::path &p_input, const std::filesystem::path &p_output);
}
