#include "optcore/solver.h"

#include "utils/validation.h"

#include <set>

namespace morphopt
{
    std::vector<std::string> Solver::devices(const std::string &p_main) const
    {
        return m_process_devices.empty() ? std::vector<std::string>{p_main} : m_process_devices;
    }

    void Solver::configure(const FEAParams &p_fea)
    {
        using namespace detail;
        const auto &steps = p_fea.m_work_conditions;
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

    torchfea::api::FEAController Solver::solve(torchfea::api::FEAController p_fe, const FEAParams &p_fea,
                                               const std::string &p_main) const
    {
        torchfea::api::StaticOptions options;
        options.m_tolerance = 1e-4;
        options.m_worker_devices = this->devices(p_main);
        p_fe.set_solver(options);
        auto solver = p_fe.get_solver();
        for (const auto &group : this->m_task_step_list)
        {
            const char *parent = nullptr;
            for (const auto &step : group)
            {
                solver.add_step(p_fea.m_work_conditions.at(step), parent);
                parent = step.c_str();
            }
        }
        p_fe.solve();
        for (const auto &step : p_fea.m_steps)
        {
            detail::require(solver.get_result(step).get_info().m_converged, "FEA did not converge: " + step);
        }
        return p_fe;
    }
}
