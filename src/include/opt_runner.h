#pragma once

#include "optcore/controller.h"

#include <filesystem>

namespace morphopt
{
    /// Load and initialize a task without starting a solve.
    ///
    /// @param[in] p_path JSON task document.
    /// @return Controller with validated model, solver, updater and objective.
    Controller load_task(const std::filesystem::path &p_path);

    /// Run or resume an optimization under worker supervision.
    ///
    /// @param[in] p_argc Argument count.
    /// @param[in] p_argv Command line arguments.
    /// @return Process exit status.
    int optimize(int p_argc, char **p_argv);
}
