#pragma once

#include "simp/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// Weak quadratic regularizer on the sum of raw material controls.
    class DensityFieldMinimize final : public MaterialObjective
    {
    public:
        /// Configure the magnitude of the field regularizer.
        ///
        /// @param[in] p_scale Coefficient applied to the squared, shifted sum.
        explicit DensityFieldMinimize(double p_scale = 1.e-7)
            : MaterialObjective("DensityFieldMinimize"), m_scale(p_scale)
        {
        }

        /// Evaluate the regularizer on a trial field.
        ///
        /// @param[in] p_cps Trial logits.
        /// @return Scaled square of one plus the sum of logits.
        [[nodiscard]] at::Tensor evaluate(const at::Tensor &p_cps) const override;

    private:
        double m_scale; ///< Regularization scale.
    };
}
