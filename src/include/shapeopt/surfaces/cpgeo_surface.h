#pragma once

#include "optcore/validation.h"
#include "shapeopt/surfaces/base_surface.h"

#include "shapeopt/surfaces/cpgeo_constraints.h"

#include <array>
#include <vector>

namespace morphopt
{
    /// Initial CPGEO shape before control mesh construction.
    struct CPGEOSurface : ControlPointSurface
    {
        std::vector<std::array<double, 16>> m_generators; ///< Ordered mirror and rotation generators.
        double m_r0;                                      ///< Unperturbed radius.
        double m_length;                                  ///< Distance between caps.
        double m_seed_size;                               ///< Target control mesh spacing.
        std::array<double, 3> m_init_location;            ///< Sphere center or center of the bottom cap.
        double m_perturbation_L;                          ///< Axial perturbation wavelength.
        bool m_fix_end_caps;                              ///< Pin the cap control points.
        bool m_is_sphere = false;                         ///< Start from a closed spherical lattice.

        /// Define a spherical control surface without end caps.
        ///
        /// @param[in] p_name Part-local name in surface order.
        /// @param[in] p_updatable Include control points in shape updates.
        /// @param[in] p_radius Initial radius.
        /// @param[in] p_seed Target spacing of control points.
        /// @param[in] p_location Center of the sphere.
        CPGEOSurface(const std::string &p_name, bool p_updatable, double p_radius, double p_seed,
                     std::array<double, 3> p_location);

        /// Define a cylindrical control surface.
        ///
        /// @param[in] p_name Part-local name in surface order.
        /// @param[in] p_updatable Include control points in shape updates.
        /// @param[in] p_radius Initial radius.
        /// @param[in] p_length Cylinder height.
        /// @param[in] p_seed Target spacing of control points.
        /// @param[in] p_location Bottom center.
        /// @param[in] p_perturbation Axial perturbation wavelength.
        /// @param[in] p_fixed Pin the cap control points.
        CPGEOSurface(const std::string &p_name, bool p_updatable, double p_radius, double p_length, double p_seed,
                     std::array<double, 3> p_location, double p_perturbation, bool p_fixed);
    };
}
