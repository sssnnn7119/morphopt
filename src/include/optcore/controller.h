#pragma once

#include "optcore/history.h"
#include "optcore/objfunc.h"
#include "optcore/solver.h"
#include "optcore/updaters.h"
#include "utils/json.h"

#include <memory>

namespace morphopt
{

    /// Own the components of one optimization task.
    struct Controller
    {
        std::string m_label;
        std::string m_result_folder;
        std::filesystem::path m_run_dir; ///< Bound archive, empty until a new run starts.
        std::unique_ptr<Params> m_params;
        std::unique_ptr<Solver> m_solver;
        std::unique_ptr<Updaters> m_updater;
        std::unique_ptr<ObjectiveFunction> m_objfun;
        History m_history; ///< Committed optimization steps.

        /// Assemble and validate one executable optimization.
        ///
        /// @param[in] p_label Run label.
        /// @param[in] p_result_folder Parent directory for results.
        /// @param[in] p_params Registered model and load cases.
        /// @param[in] p_solver Work-condition solver.
        /// @param[in] p_updater Updates bound to the registered parts.
        /// @param[in] p_objective Scalar objective and its dependencies.
        Controller(std::string p_label, std::string p_result_folder, std::unique_ptr<Params> p_params,
                   std::unique_ptr<Solver> p_solver, std::unique_ptr<Updaters> p_updater,
                   std::unique_ptr<ObjectiveFunction> p_objective);
        virtual ~Controller() = default;
        Controller(Controller &&) noexcept = default;

        /// Load a file-based task from a run without initializing its devices or reading a design.
        ///
        /// @param[in] p_root Existing result directory.
        /// @return Controller ready for solver placement and checkpoint selection.
        static Controller load(const std::filesystem::path &p_root);

        /// Start optimization with the selected runtime device and solver placement.
        ///
        /// @param[in] p_device Main device for design updates and the default solver worker.
        /// @param[in] p_count Number of steps to execute, zero to continue until stopped.
        /// @param[in] p_start_step First one-based step to compute, zero to continue at the latest commit.
        /// @param[in] p_keep_original Create a separate archive when recomputing a previous step.
        /// @return Absolute result directory.
        virtual std::filesystem::path optimize(const std::string &p_device, int p_count = 0, int p_start_step = 0,
                                               bool p_keep_original = false);

    protected:
        /// Build, solve, differentiate and update the current design.
        ///
        /// @param[in] p_device Main device for this invocation.
        /// @param[in] p_prepared Whether a checkpoint was already read before replacing later results.
        /// @return History row ready for commit.
        virtual Json step(const std::string &p_device, bool p_prepared);

        /// Write all component checkpoints before publishing the history row.
        ///
        /// @param[in] p_log Run log directory.
        /// @param[in] p_record Observations for the completed step.
        virtual void save(const std::filesystem::path &p_log, const Json &p_record);
    };
}
