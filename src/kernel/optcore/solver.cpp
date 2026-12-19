#include "optcore/solver.h"

#include <pybind11/stl.h>

#include <set>

namespace morphopt
{
    Solver::Solver(const Json &p_settings, const Params &p_params)
    {
        using namespace detail;
        p_settings.at("process_devices").get_to(this->m_process_devices);
        const auto &count = p_settings.at("num_process");
        require(!this->m_process_devices.empty() && count.is_number_integer() &&
                    count == this->m_process_devices.size(),
                "num_process must match process_devices");
        for (const auto &device : this->m_process_devices)
        {
            require(!device.empty(), "Empty worker device");
        }
        const auto &steps = p_params.m_feamodel.m_fea_steps_params;
        if (p_settings.contains("task_step_list"))
        {
            p_settings.at("task_step_list").get_to(this->m_task_step_list);
        }
        std::set<std::string> seen;
        for (const auto &group : this->m_task_step_list)
        {
            require(!group.empty(), "Empty solver group");
            for (const auto &name : group)
            {
                require(steps.contains(name) && seen.insert(name).second, "Unknown or repeated solver step: " + name);
            }
        }
        for (const auto &name : p_params.m_feamodel.m_steps)
        {
            if (!seen.contains(name))
            {
                this->m_task_step_list.push_back({name});
            }
        }
    }

    pybind11::dict Solver::solve(pybind11::object &p_fe, const FEAParams &p_fea) const
    {
        namespace py = pybind11;
        py::dict results;
        const auto torchfea = py::module_::import("torchfea");
        py::object options = p_fe.attr("solver").attr("options");
        options.attr("worker_devices") = py::cast(this->m_process_devices);
        p_fe.attr("set_solver")(torchfea.attr("StaticImplicitSolver")(options));
        for (const auto &group : this->m_task_step_list)
        {
            py::object parent = py::none();
            for (const auto &step : group)
            {
                p_fe.attr("solver").attr("add_step")(p_fea.work_condition(step), parent);
                parent = py::str(step);
            }
        }
        p_fe.attr("solver").attr("set_initial_guess")(py::dict());
        for (auto result : p_fe.attr("solve")())
        {
            auto name = result.attr("name").cast<std::string>();
            detail::require(result.attr("converged").cast<bool>(), "FEA did not converge: " + name);
            results[py::str(name)] = result;
        }
        detail::require(py::len(results) == p_fea.m_steps.size(), "Incomplete FEA results");
        return results;
    }
}
