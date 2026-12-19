#pragma once

#include "optcore/history.h"
#include "optcore/objfunc.h"
#include "optcore/solver.h"
#include "optcore/updaters.h"

namespace morphopt
{

    /// Own the components of one optimization task.
    struct Controller
    {
        std::string m_label;
        std::string m_result_folder;
        std::string m_device;
        Params m_params;
        Solver m_solver;
        Updaters m_updater;
        ObjectiveFunction m_objfun;
        History m_history; ///< Committed optimization steps.

        /// Assemble and validate one executable optimization.
        ///
        /// @param[in] p_label Run label.
        /// @param[in] p_result_folder Parent directory for results.
        /// @param[in] p_device Main execution device.
        /// @param[in] p_params Registered model and load cases.
        /// @param[in] p_solver Work-condition solver.
        /// @param[in] p_updater Updates bound to the registered parts.
        /// @param[in] p_objective Scalar objective and its dependencies.
        Controller(std::string p_label, std::string p_result_folder, std::string p_device, Params p_params,
                   Solver p_solver, Updaters p_updater, ObjectiveFunction p_objective);

        /// Run consecutive outer steps in the current process.
        ///
        /// @param[in] p_root Timestamped result directory.
        /// @param[in] p_count Additional steps, or zero to continue until stopped.
        void opt_loop(const std::filesystem::path &p_root, int p_count);

    private:
        /// Build, solve, differentiate and update the current design.
        ///
        /// @param[in] p_root Timestamped result directory.
        /// @return History row ready for commit.
        Json step(const std::filesystem::path &p_root);

        /// Write all component checkpoints before publishing the history row.
        ///
        /// @param[in] p_log Run log directory.
        /// @param[in] p_record Observations for the completed step.
        void save(const std::filesystem::path &p_log, const Json &p_record);
    };
}
