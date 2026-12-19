#pragma once

#include "optcore/history.h"
#include "optcore/objfunc.h"
#include "optcore/solver.h"
#include "optcore/updaters.h"

namespace morphopt
{
    class PythonVariables;

    /// Own the components initialized from one .morph task.
    struct Controller
    {
        std::string m_label;
        std::string m_result_folder;
        std::string m_device;
        std::size_t m_restart_per_iteration;
        Params m_params;
        Solver m_solver;
        Updaters m_updater;
        ObjectiveFunction m_objfun;
        History m_history; ///< Committed optimization steps.

        /// Build components in dependency order without executing user code.
        ///
        /// @param[in] p_task Parsed task document.
        explicit Controller(const Json &p_task);

        /// Run consecutive outer steps in the active worker interpreter.
        ///
        /// @param[in] p_root Timestamped result directory.
        /// @param[in] p_count Number of additional steps.
        void opt_loop(const std::filesystem::path &p_root, int p_count);

    private:
        /// Construct the registered components from indexed nodes.
        ///
        /// @param[in] p_task Root execution settings.
        /// @param[in] p_nodes Unique components indexed by kind.
        Controller(const Json &p_task, const Json &p_nodes);

        /// Build, solve, differentiate and update the current design.
        ///
        /// @param[in] p_root Timestamped result directory.
        /// @param[in] p_variables Compiled custom objective variables.
        /// @return History row ready for commit.
        Json step(const std::filesystem::path &p_root, const PythonVariables &p_variables);

        /// Write all component checkpoints before publishing the history row.
        ///
        /// @param[in] p_log Run log directory.
        /// @param[in] p_record Observations for the completed step.
        void save(const std::filesystem::path &p_log, const Json &p_record);
    };
}
