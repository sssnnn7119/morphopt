#pragma once

namespace morphopt
{
    struct Controller;

    /// Check, run or resume a task using command-line arguments.
    ///
    /// @param[in] p_argc Argument count.
    /// @param[in] p_argv Command, optional input path and execution options.
    /// @param[in] p_define_task Compiled task definition, or null to read a .morph file.
    /// @return Zero on success, one for task errors and two for invalid usage.
    int run_cli(int p_argc, char **p_argv, Controller (*p_define_task)() = nullptr);
}
