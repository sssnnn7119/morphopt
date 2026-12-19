#include "opt_runner.h"
#include "optcore/python_variable.h"

#include <pybind11/embed.h>

#include <iostream>
#include <string_view>

/// Validate a single MorphOpt task and print the assembled configuration.
///
/// @param[in] p_argc Argument count.
/// @param[in] p_argv Executable, command and task path.
/// @return Zero for a valid task, one on input errors and two on invalid usage.
extern "C" __attribute__((visibility("default"))) int morphopt_main(int p_argc, char **p_argv)
{
    if (p_argc < 3 || (std::string_view(p_argv[1]) == "check" && p_argc != 3))
    {
        std::cerr << "Usage: morphopt check TASK.morph | run TASK.morph [--output DIR] | resume RUN [--iterations N] "
                     "[--device DEVICE]\n";
        return 2;
    }
    try
    {
        if (std::string_view(p_argv[1]) != "check")
        {
            return morphopt::optimize(p_argc, p_argv);
        }
        const auto task = morphopt::load_task(p_argv[2]);
        if (!task.m_objfun.m_python.empty())
        {
            pybind11::scoped_interpreter interpreter{};
            try
            {
                morphopt::PythonVariables::check(task.m_objfun);
            }
            catch (const pybind11::error_already_set &error)
            {
                throw std::runtime_error(error.what());
            }
        }
        std::cout << "Task: " << task.m_label << "\nDevice: " << task.m_device << '\n';
        for (const auto &part : task.m_params.m_geometry.interfaces())
        {
            std::cout << "Part: " << part->m_name << " (" << part->m_surface_sets.size() << " surfaces)\n";
        }
        std::cout << "Workers: " << morphopt::Json(task.m_solver.m_process_devices).dump()
                  << "\nGroups: " << morphopt::Json(task.m_solver.m_task_step_list).dump()
                  << "\nUpdater: " << task.m_updater.m_device << "\nObjective: " << task.m_objfun.m_expression
                  << "\nConfiguration checked. No user code or optimization was run.\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << p_argv[2] << ": " << error.what() << '\n';
        return 1;
    }
}
