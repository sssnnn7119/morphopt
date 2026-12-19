#pragma once

#include <ATen/core/Tensor.h>
#include <filesystem>
#include <vector>

namespace morphopt
{
    /// Limited-memory symmetric rank-one model of the physical objective in design coordinates.
    class QuadraticHistory
    {
    public:
        /// Start with a zero Hessian and no observations.
        ///
        /// @param[in] p_memory_size Maximum number of accepted step and gradient pairs.
        explicit QuadraticHistory(int p_memory_size = 10);

        /// Forget the observation anchor and all curvature pairs.
        void clear();

        /// Record one equilibrium and its unscaled objective gradient.
        ///
        /// @param[in] p_point Observed physical design coordinates.
        /// @param[in] p_gradient Physical gradient in the same order as the design.
        /// @param[in] p_layout Block sizes and activity flags, when the layout may change.
        void observe(const at::Tensor &p_point, const at::Tensor &p_gradient, std::vector<int64_t> p_layout = {});

        /// Count retained design and gradient differences.
        ///
        /// @return Number of accepted pairs in the current layout.
        [[nodiscard]] std::size_t history_size() const;

        /// Evaluate the objective change relative to the latest observation.
        ///
        /// @param[in] p_point Trial coordinates.
        /// @return Linear change plus the signed quadratic correction.
        [[nodiscard]] at::Tensor operator()(const at::Tensor &p_point) const;

        /// Save the anchor and retained pairs.
        ///
        /// @param[in] p_folder Objective checkpoint directory.
        /// @param[in] p_step Completed iteration.
        void save(const std::filesystem::path &p_folder, int p_step) const;

        /// Restore the anchor and rebuild the retained Hessian factors.
        ///
        /// @param[in] p_folder Objective checkpoint directory.
        /// @param[in] p_step Saved iteration.
        void load(const std::filesystem::path &p_folder, int p_step);

    private:
        int m_memory_size;                      ///< Accepted pair limit.
        std::vector<int64_t> m_layout;          ///< Layout at the observation anchor.
        at::Tensor m_point, m_gradient;         ///< Last observed design and physical derivative.
        at::Tensor m_steps, m_changes;          ///< Retained differences in chronological row order.
        at::Tensor m_residuals, m_denominators; ///< Signed SR1 corrections for batched trial evaluation.

        /// Form a correction using the current Hessian and reject ill-conditioned denominators.
        ///
        /// @param[in] p_step Difference between observed designs.
        /// @param[in] p_change Corresponding gradient difference.
        /// @return True when the residual defines a usable rank-one update.
        bool append_factor(const at::Tensor &p_step, const at::Tensor &p_change);

        /// Recompute each signed correction after truncation or restoration.
        void rebuild();
    };
}
