#pragma once

#include "utils/json.h"

#include <filesystem>

namespace at
{
    class Tensor;
}

namespace morphopt
{
    class BaseUpdater;

    /// Policy used by an updater to schedule its subproblem solves.
    class UpdateStrategy
    {
    public:
        /// Release the concrete policy owned by the updater.
        virtual ~UpdateStrategy() = default;

        /// Prepare policy-dependent data before the constraints freeze their integration weights.
        virtual void prepare_constraints([[maybe_unused]] BaseUpdater &p_updater) const {}

        /// Schedule solves for one initialized updater.
        ///
        /// @param[in,out] p_updater Owner of the objective and constraints.
        /// @param[in] p_origin Initial increments in design coordinates.
        /// @return Accepted increment after all trials.
        virtual at::Tensor solve_update(BaseUpdater &p_updater, const at::Tensor &p_origin) = 0;

        /// Report strategy observations before the first trial.
        ///
        /// @return Fields for the current history row.
        [[nodiscard]] virtual Json history_data() const = 0;

        /// Restore calibration from a committed checkpoint.
        ///
        /// @param[in] p_folder Strategy archive directory.
        /// @param[in] p_step Last committed iteration.
        virtual void load(const std::filesystem::path &p_folder, int p_step) = 0;

        /// Save the persistent policy state.
        ///
        /// @param[in] p_folder Strategy archive directory.
        /// @param[in] p_step Completed iteration.
        virtual void save(const std::filesystem::path &p_folder, int p_step) const = 0;
    };

    /// Solve once with a constant coefficient on all penalties.
    class FixedUpdate : public UpdateStrategy
    {
    public:
        /// Set the constraint coefficient.
        ///
        /// @param[in] p_weight Weight shared by the registered constraints.
        explicit FixedUpdate(double p_weight = 1) : m_weight(p_weight) {}

        /// Apply the configured weight and run the inner solver.
        ///
        /// @param[in,out] p_updater Configured subproblem.
        /// @param[in] p_origin Initial perturbation.
        /// @return Accepted trial increment.
        at::Tensor solve_update(BaseUpdater &p_updater, const at::Tensor &p_origin) override;

        /// Return additional strategy observations.
        ///
        /// @return Empty object for a fixed policy.
        [[nodiscard]] Json history_data() const override { return Json::object(); }

        /// A fixed policy carries no state across steps.
        ///
        /// @param[in] p_folder Strategy directory.
        /// @param[in] p_step Completed outer step.
        void save(const std::filesystem::path &p_folder, int p_step) const override {}

        /// No policy state needs to be restored.
        ///
        /// @param[in] p_folder Strategy directory.
        /// @param[in] p_step Previously completed outer step.
        void load(const std::filesystem::path &p_folder, int p_step) override {}

    private:
        double m_weight; ///< Constant penalty coefficient.
    };

}
