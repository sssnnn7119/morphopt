#include "opt_runner.h"
#include "optcore/python_variable.h"

#include <pybind11/embed.h>
#include <pybind11/stl.h>

#include <iostream>

namespace py = pybind11;

/// Evaluate the actual task expression on two CPU equilibria.
///
/// @param[in] p_argv Test program, bending task and TorchFEA fixture.
/// @return Zero when the adjoint matches the finite difference.
int main(int, char **p_argv)
{
    py::scoped_interpreter interpreter{};
    try
    {
        const auto task = morphopt::load_task(p_argv[1]);
        const morphopt::PythonVariables variables(task.m_objfun);
        py::dict fixture;
        py::eval_file(p_argv[2], fixture);
        const auto objective =
            py::cpp_function([&variables](const py::dict &p_states) { return variables.evaluate(p_states); });
        std::map<std::string, double> loads;
        for (const auto &[step, values] : task.m_params.m_feamodel.m_fea_steps_params)
        {
            loads.emplace(step, values.at("pressure_1").at(0));
        }
        fixture["verify"](objective, loads);
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
