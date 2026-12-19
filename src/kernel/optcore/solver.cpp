#include "optcore/solver.h"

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

    void Solver::solve(torchfea::FEAController &p_fe, const FEAParams &p_fea) const
    {
        torchfea::StaticOptions options;
        options.m_tolerance = 1e-4;
        options.m_worker_devices.clear();
        for (const auto &device : this->m_process_devices)
        {
            options.m_worker_devices.emplace_back(device);
        }
        p_fe.set_solver(std::make_unique<torchfea::StaticImplicitSolver>(options));
        auto &solver = p_fe.get_solver();
        for (const auto &group : this->m_task_step_list)
        {
            std::optional<std::string> parent;
            for (const auto &step : group)
            {
                solver.add_step(p_fea.work_condition(step), parent);
                parent = step;
            }
        }
        p_fe.solve();
        for (const auto &step : p_fea.m_steps)
        {
            detail::require(solver.get_result(step).m_converged, "FEA did not converge: " + step);
        }
    }
}
