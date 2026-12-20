#pragma once

#include "utils/json.h"

#include <filesystem>

namespace morphopt
{
    /// Inspect one archived equilibrium or independently solve an edited load case on the CPU.
    ///
    /// @param[in] p_request Model path, optional saved case and result, and optional enabled load vectors.
    /// @param[in] p_prefix File prefix for the VTP contours, tables, metadata and private solve archives.
    void analyze(const Json &p_request, const std::filesystem::path &p_prefix);
}
