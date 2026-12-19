#pragma once

#include "optcore/task.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// Cylindrical envelope aligned with the Z axis.
    struct Cylinder : BaseConstraints
    {
        double m_radius; ///< Outer radius in model units.
        double m_height; ///< Axial extent in model units.
        double m_bottom; ///< Lower Z coordinate in model units.

        /// Read the cylindrical design envelope.
        ///
        /// @param[in] p_settings Cylinder parameters.
        explicit Cylinder(const Json &p_settings)
            : m_radius(detail::positive(p_settings, "radius")), m_height(detail::positive(p_settings, "height")),
              m_bottom(p_settings.at("bottom").get<double>())
        {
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
