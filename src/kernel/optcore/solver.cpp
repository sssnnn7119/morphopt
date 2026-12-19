#include "optcore/solver.h"

#include <set>

namespace morphopt
{
    Solver::Solver(std::vector<std::string> p_devices, std::vector<std::vector<std::string>> p_groups)
        : m_process_devices(std::move(p_devices)), m_task_step_list(std::move(p_groups))
    {
        using namespace detail;
        require(!m_process_devices.empty(), "Missing process_devices");
        for (const auto &device : this->m_process_devices)
        {
            require(!device.empty(), "Empty worker device");
        }
    }

    void Solver::configure(const FEAParams &p_fea)
    {
        using namespace detail;
        const auto &steps = p_fea.m_fea_steps_params;
        std::set<std::string> seen;
        for (const auto &group : this->m_task_step_list)
        {
            require(!group.empty(), "Empty solver group");
            for (const auto &name : group)
            {
                require(steps.contains(name) && seen.insert(name).second, "Unknown or repeated solver step: " + name);
            }
        }
        for (const auto &name : p_fea.m_steps)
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
