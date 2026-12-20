#include "cli/command.h"

/// Run a file-based optimization command.
///
/// @param[in] p_argc Argument count.
/// @param[in] p_argv Command, task or archive path and execution options.
/// @return Exit status of the requested command.
int main(int p_argc, char **p_argv)
{
    return morphopt::run_cli(p_argc, p_argv);
}
