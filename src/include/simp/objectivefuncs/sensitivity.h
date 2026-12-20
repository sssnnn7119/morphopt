#pragma once

#include "optcore/quadratichistory.h"
#include "simp/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// Separable reciprocal model of the objective in bounded logit coordinates.
    class Sensitivity final : public MaterialObjective
    {
    public:
        /// Create a reciprocal model before observing a design.
        Sensitivity() : MaterialObjective("Sensitivity") {}

        /// Select the reciprocal asymptote according to each signed physical derivative.
        ///
        /// @param[in] p_gradient Unscaled physical gradient.
        /// @param[in] p_cps Current control logits.
        /// @param[in] p_length Maximum movement per control.
        void initialize(const at::Tensor &p_gradient, const at::Tensor &p_cps, double p_length) override;

        /// Predict a change in the physical objective.
        ///
        /// @param[in] p_cps Trial logits.
        /// @return Differentiable scalar change.
        [[nodiscard]] at::Tensor evaluate(const at::Tensor &p_cps) const override;

    private:
        at::Tensor m_origin;         ///< Reference logits.
        at::Tensor m_gradient;       ///< Raw physical gradient.
        at::Tensor m_signed_inverse; ///< Signed reciprocal movement limits.
    };

    /// Signed quadratic model using consecutive physical observations of the material.
    class QuadraticSensitivity final : public MaterialObjective
    {
    public:
        /// Set the retained history length.
        ///
        /// @param[in] p_memory_size Maximum number of accepted SR1 pairs.
        explicit QuadraticSensitivity(int p_memory_size = 10)
            : MaterialObjective("QuadraticSensitivity"), m_history(p_memory_size)
        {
        }

        /// Record the current design and its physical gradient.
        ///
        /// @param[in] p_gradient Unscaled physical gradient.
        /// @param[in] p_cps Current control logits.
        /// @param[in] p_length Movement limit applied externally by the updater.
        void initialize(const at::Tensor &p_gradient, const at::Tensor &p_cps, double p_length) override;

        /// Predict a change in the physical objective.
        ///
        /// @param[in] p_cps Trial logits.
        /// @return Differentiable scalar change.
        [[nodiscard]] at::Tensor evaluate(const at::Tensor &p_cps) const override { return this->m_history(p_cps); }

        /// Save the signed rank-one approximation.
        ///
        /// @param[in] p_folder Objective checkpoint directory.
        /// @param[in] p_step Completed outer step.
        void save(const std::filesystem::path &p_folder, int p_step) const override
        {
            this->m_history.save(p_folder, p_step);
        }

        /// Restore the signed rank-one approximation.
        ///
        /// @param[in] p_folder Objective checkpoint directory.
        /// @param[in] p_step Saved outer step.
        void load(const std::filesystem::path &p_folder, int p_step) override
        {
            this->m_history.load(p_folder, p_step);
        }

    private:
        QuadraticHistory m_history; ///< Observations in material control order.
    };
}
