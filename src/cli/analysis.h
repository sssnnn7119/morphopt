#pragma once

#include "utils/json.h"

#include <filesystem>

namespace morphopt
{
    /// Sample an archived control surface or SIMP field for the desktop export dialog.
    ///
    /// @param[in] p_request Checkpoint and either surface spacing, image grid or voxel spacing.
    /// @param[in] p_output Destination for the sampled triangles or the scalar volume.
    void sample(const Json &p_request, const std::filesystem::path &p_output);

    /// Inspect one archived equilibrium or independently solve an edited load case on the CPU.
    ///
    /// @param[in] p_request Model path, optional saved case and result, and optional enabled load vectors.
    /// @param[in] p_prefix File prefix for the VTP contours, tables, metadata and private solve archives.
    void analyze(const Json &p_request, const std::filesystem::path &p_prefix);
}
