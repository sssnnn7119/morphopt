#pragma once

#include "utils/json.h"

#include <filesystem>

namespace morphopt
{
    /// Sample an archived control surface or SIMP field.
    ///
    /// @param[in] p_request Checkpoint and either surface spacing, image grid or voxel spacing.
    /// @param[in] p_output Destination for the sampled triangles or the scalar volume.
    void sample(const Json &p_request, const std::filesystem::path &p_output);
}
