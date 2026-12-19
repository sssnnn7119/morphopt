#pragma once

#include "optcore/modelparams/params.h"

#include <controller.h>

#include <string>
#include <vector>

namespace morphopt
{
    /// Ordered work-condition chains for the TorchFEA workers.
    struct Solver
    {
        std::vector<std::string> m_process_devices;
        std::vector<std::vector<std::string>> m_task_step_list;

        /// Set the worker devices and explicit load chains.
        ///
        /// @param[in] p_devices TorchFEA worker devices in order.
        /// @param[in] p_groups Explicit load chains, one per root.
        explicit Solver(std::vector<std::string> p_devices, std::vector<std::vector<std::string>> p_groups = {});

        /// Resolve chains and append unlisted cases as independent roots.
        ///
        /// @param[in] p_fea Registered load cases.
        void configure(const FEAParams &p_fea);

        /// Solve the registered chains on TorchFEA workers.
        ///
        /// @param[in,out] p_fe Initialized model for this design.
        /// @param[in] p_fea Registered load cases.
        void solve(torchfea::FEAController &p_fe, const FEAParams &p_fea) const;
    };
}
