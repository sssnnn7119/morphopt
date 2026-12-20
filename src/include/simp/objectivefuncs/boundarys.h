#pragma once

#include "simp/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// Polynomial barrier on one side of a control logit interval.
    class MaterialBound : public MaterialConstraint
    {
    public:
        /// Penalize controls past the activation threshold.
        ///
        /// @param[in] p_cps Flattened control logits.
        /// @return Sum of polynomial violations.
        [[nodiscard]] at::Tensor evaluate(const at::Tensor &p_cps) const override;

    protected:
        /// Choose the side and activation threshold of the barrier.
        ///
        /// @param[in] p_lower True for a lower bound.
        /// @param[in] p_limit Bound including the activation offset.
        /// @param[in] p_power Barrier exponent.
        MaterialBound(bool p_lower, double p_limit, int p_power)
            : MaterialConstraint(p_lower ? "MinValue" : "MaxValue"), m_lower(p_lower), m_limit(p_limit),
              m_power(p_power)
        {
        }

    private:
        bool m_lower;   ///< Select the constrained direction.
        double m_limit; ///< Activation point.
        int m_power;    ///< Polynomial exponent.
    };

    /// Lower barrier for field controls.
    struct MinValue final : MaterialBound
    {
        /// Set the minimum control value.
        ///
        /// @param[in] p_min Minimum logit.
        /// @param[in] p_threshold Offset toward the feasible region.
        /// @param[in] p_power Barrier exponent.
        MinValue(double p_min, double p_threshold = 0, int p_power = 3)
            : MaterialBound(true, p_min + p_threshold, p_power)
        {
        }
    };

    /// Upper barrier for field controls.
    struct MaxValue final : MaterialBound
    {
        /// Set the maximum control value.
        ///
        /// @param[in] p_max Maximum logit.
        /// @param[in] p_threshold Offset toward the feasible region.
        /// @param[in] p_power Barrier exponent.
        MaxValue(double p_max, double p_threshold = 0, int p_power = 3)
            : MaterialBound(false, p_max - p_threshold, p_power)
        {
        }
    };
}
