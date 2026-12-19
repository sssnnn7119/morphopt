#pragma once

#include "optcore/modelparams/params.h"

#include <pybind11/pytypes.h>

#include <string>
#include <vector>

namespace morphopt
{
    /// Ordered work-condition chains for the TorchFEA workers.
    struct Solver
    {
        std::vector<std::string> m_process_devices;
        std::vector<std::vector<std::string>> m_task_step_list;

        /// Validate explicit chains and append unlisted cases as independent roots.
        ///
        /// @param[in] p_settings Solver node parameters.
        /// @param[in] p_params Registered model shared with the updater.
        Solver(const Json &p_settings, const Params &p_params);

        /// Solve the registered chains on TorchFEA workers.
        ///
        /// @param[in,out] p_fe Initialized model for this design.
        /// @param[in] p_fea Registered load cases.
        /// @return Converged results keyed by step.
        pybind11::dict solve(pybind11::object &p_fe, const FEAParams &p_fea) const;
    };
}
