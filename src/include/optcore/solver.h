#pragma once

#include "optcore/modelparams/params.h"

#include <torchfea.hpp>

#include <string>
#include <vector>

namespace morphopt
{
    /// Ordered work-condition chains for the TorchFEA workers.
    struct Solver
    {
        virtual ~Solver() = default;

        std::vector<std::vector<std::string>> m_task_step_list;

        /// Define load chains independently of their execution devices.
        ///
        /// @param[in] p_groups Explicit load chains, one per root.
        explicit Solver(std::vector<std::vector<std::string>> p_groups = {}) : m_task_step_list(std::move(p_groups)) {}

        /// Select one device per TorchFEA worker for subsequent solves.
        ///
        /// @param[in] p_devices Ordered workers. An empty list uses the main device.
        virtual void set_devices(std::vector<std::string> p_devices) { m_process_devices = std::move(p_devices); }

        /// Resolve the worker list at launch without changing explicit placement.
        ///
        /// @param[in] p_main Main optimization device.
        /// @return Effective worker assignments in solver order.
        [[nodiscard]] virtual std::vector<std::string> devices(const std::string &p_main) const;

        /// Resolve chains and append unlisted cases as independent roots.
        ///
        /// @param[in] p_fea Registered load cases.
        virtual void configure(const FEAParams &p_fea);

        /// Solve the registered chains on TorchFEA workers.
        ///
        /// @param[in] p_fe Initialized model for this design.
        /// @param[in] p_fea Registered load cases.
        /// @param[in] p_main Main device used when no workers were selected.
        /// @return Model with converged results for all load cases.
        [[nodiscard]] virtual torchfea::api::FEAController solve(torchfea::api::FEAController p_fe,
                                                                 const FEAParams &p_fea,
                                                                 const std::string &p_main) const;

    private:
        std::vector<std::string> m_process_devices; ///< Optional override, never loaded from a task file.
    };
}
