#pragma once

#include "optcore/task.h"
#include "shapeopt/surfaces/base_surface.h"

#include "shapeopt/surfaces/cpgeo_constraints.h"

#include <array>
#include <vector>

namespace morphopt
{
    /// Initial cylinder before control mesh construction.
    struct CPGEOSurface : ControlPointSurface
    {
        std::vector<CPGEOMirrorConstraint> m_symmetry_constraints; ///< Reflections applied to this control mesh.
        double m_r0;                                               ///< Unperturbed radius.
        double m_length;                                           ///< Distance between caps.
        double m_seed_size;                                        ///< Target control mesh spacing.
        std::array<double, 3> m_init_location;                     ///< Center of the bottom cap.
        double m_perturbation_L;                                   ///< Axial perturbation wavelength.
        bool m_fix_end_caps;                                       ///< Pin the cap control points.

        /// Read a CPGEO cylinder before generating its control mesh.
        ///
        /// @param[in] p_name Surface name assigned in declaration order.
        /// @param[in] p_settings Surface parameters.
        CPGEOSurface(const std::string &p_name, const Json &p_settings);
    };
}
