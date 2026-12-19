#pragma once

#include <filesystem>

namespace morphopt
{
    struct Params;
    class ObjectiveFunction;

    /// Save solved surfaces, control nets, displacements and density before the accepted update.
    ///
    /// @param[in] p_params Solved design with retained sampling.
    /// @param[in] p_objective Live model and step results.
    /// @param[in] p_log Run log directory.
    /// @param[in] p_step One-based solved iteration.
    void save_snapshot(const Params &p_params, const ObjectiveFunction &p_objective, const std::filesystem::path &p_log,
                       int p_step);
}
