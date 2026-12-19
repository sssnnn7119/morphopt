#pragma once

#include "optcore/validation.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// Bound surface curvature during a shape update.
    struct Fairness : BaseConstraints
    {
        double m_max_curvature; ///< Maximum curvature in inverse model lengths.

        /// Set the upper curvature bound.
        ///
        /// @param[in] p_max_curvature Positive curvature limit.
        explicit Fairness(double p_max_curvature) : m_max_curvature(p_max_curvature)
        {
            detail::require(p_max_curvature > 0, "Invalid max_curvature");
            m_barrier.m_name = "Fairness_0";
        }

        /// Evaluate the Fairness penalty in surface order.
        ///
        /// @param[in] p_values Current differentiable surface fields.
        /// @param[in] p_tolerance Transition relaxation.
        /// @param[in] p_probe Enable the calibration slope.
        /// @param[in] p_measure Collect peak violations.
        /// @return Unweighted integral.
        at::Tensor operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe,
                              bool p_measure) override;
    };
}
