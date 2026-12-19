#pragma once

#include "optcore/validation.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// Cylindrical envelope aligned with the Z axis.
    struct Cylinder : BaseConstraints
    {
        double m_radius; ///< Outer radius in model units.
        double m_height; ///< Axial extent in model units.
        double m_bottom; ///< Lower Z coordinate in model units.

        /// Define the cylindrical design envelope.
        ///
        /// @param[in] p_radius Outer radius.
        /// @param[in] p_height Axial extent.
        /// @param[in] p_bottom Lower Z coordinate.
        Cylinder(double p_radius, double p_height, double p_bottom)
            : m_radius(p_radius), m_height(p_height), m_bottom(p_bottom)
        {
            detail::require(p_radius > 0 && p_height > 0, "Invalid cylinder envelope");
            m_barrier.m_name = "Cylinder_0";
        }

        /// Evaluate the Cylinder penalty in surface order.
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
