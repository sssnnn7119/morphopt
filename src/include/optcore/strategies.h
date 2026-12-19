#pragma once

#include "optcore/task.h"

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
}
