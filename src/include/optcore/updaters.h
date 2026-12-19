#pragma once

#include "optcore/modelparams/params.h"
#include "optcore/strategies.h"

#include <ATen/core/Tensor.h>

#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace morphopt
{
    /// Update one registered model interface.
    class BaseUpdater
    {
    public:
        /// A named coefficient in registration order.
        struct Weight
        {
            std::string m_name; ///< Constraint label in logs and archives.
            double m_value = 1; ///< Fixed coefficient during one solve.
        };

        int m_max_step_iter;                               ///< Iteration budget for each solve.
        std::string m_objective_name;                      ///< Physical term shown in the inner log.
        std::vector<Weight> m_constraint_weights;          ///< Ordered as the raw penalties.
        std::string m_interface_name;                      ///< Target in the corresponding parameter collection.
        std::unique_ptr<UpdateStrategy> m_update_strategy; ///< Subproblem scheduling policy.

        /// Release the updater through the owning collection.
        virtual ~BaseUpdater() = default;

        /// Prepare the target and its frozen geometry for an outer update.
        ///
        /// @param[in] p_device Updater evaluation device.
        virtual void reinitialize(const std::string &p_device) = 0;

        /// Evaluate trial terms without committing the design.
        ///
        /// @param[in] p_x Trial design increment.
        /// @param[in] p_probe Use the calibration slope.
        /// @param[in] p_measure Record local violations.
        /// @return Physical objective followed by unweighted penalties.
        virtual std::vector<at::Tensor> closure(const at::Tensor &p_x, bool p_probe = false,
                                                bool p_measure = false) = 0;

        /// Sum the physical objective and weighted penalties in registration order.
        ///
        /// @param[in] p_terms Raw closure results.
        /// @return Differentiable scalar loss.
        [[nodiscard]] at::Tensor merit(const std::vector<at::Tensor> &p_terms) const;

        /// Solve one fixed loss with fresh optimizer history.
        ///
        /// @param[in] p_origin Initial design increment.
        /// @param[in] p_scale Positive asinh scale, or zero for the unconditioned loss.
        /// @return Last accepted design increment.
        [[nodiscard]] at::Tensor solve_subproblem(const at::Tensor &p_origin, double p_scale = 0);

        /// Select the next design without writing it to the target.
        ///
        /// @return Accepted increment in the target's coordinates.
        virtual at::Tensor update() = 0;

        /// Commit a previously accepted update to the target.
        ///
        /// @param[in] p_increment Accepted increment returned by update.
        virtual void update_variables(const at::Tensor &p_increment) = 0;

        /// Read solver counters, weights and strategy observations.
        ///
        /// @return The optimizer entry for this interface.
        [[nodiscard]] Json history_data() const;

        /// Persist the updater's step limits.
        ///
        /// @param[in] p_folder Directory for this updater.
        /// @param[in] p_step One-based completed step.
        virtual void save(const std::filesystem::path &p_folder, int p_step) const = 0;

    protected:
        int m_iteration_total = 0; ///< Inner steps across this outer update.
        int m_solve_count = 0;     ///< Number of fresh L-BFGS solves.

        /// Bind the update definition to its registered target.
        ///
        /// @param[in] p_target Component owned by Params.
        /// @param[in] p_max_step_iter Iteration budget per solve.
        BaseUpdater(const BaseModelComponent &p_target, int p_max_step_iter)
            : m_max_step_iter(p_max_step_iter), m_interface_name(p_target.m_name)
        {
        }

    private:
        struct Optimizer; ///< Inner solver implementations.
    };

    /// Registered design updates and their computation device.
    struct Updaters
    {
        std::string m_device;                                           ///< Device used by the update phase.
        std::map<std::string, std::unique_ptr<BaseUpdater>> m_geometry; ///< Geometry updates keyed by part.

        /// Resolve updater targets against the registered parts.
        ///
        /// @param[in] p_settings Updater node parameters.
        /// @param[in] p_params Registered model shared with the solver.
        Updaters(const Json &p_settings, Params &p_params);

        /// Compute all increments against the same unmodified design.
        void update();

        /// Commit the accepted increments to the registered targets.
        void update_variables();

        /// Collect counters, weights and strategy observations for all targets.
        ///
        /// @return Per-interface optimizer entries.
        [[nodiscard]] Json history_data() const;

        /// Save each updater and its strategy.
        ///
        /// @param[in] p_log Log root of the run.
        /// @param[in] p_step Completed iteration.
        void save(const std::filesystem::path &p_log, int p_step) const;

        /// Restore strategy state for the committed design.
        ///
        /// @param[in] p_log Log root of the run.
        /// @param[in] p_step Last committed iteration.
        void load(const std::filesystem::path &p_log, int p_step);

    private:
        std::map<std::string, at::Tensor> m_var_updaters; ///< Pending increments keyed by target.
    };
}
