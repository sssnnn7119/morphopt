#pragma once

#include "optcore/task.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// Bound surface curvature during a shape update.
    struct Fairness : BaseConstraints
    {
        double m_max_curvature; ///< Maximum curvature in inverse model lengths.

        /// Read the curvature limit.
        ///
        /// @param[in] p_settings Fairness parameters.
        explicit Fairness(const Json &p_settings) : m_max_curvature(detail::positive(p_settings, "max_curvature")) {}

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
