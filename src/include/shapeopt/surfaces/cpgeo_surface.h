#pragma once

#include "shapeopt/surfaces/base_surface.h"
#include "shapeopt/surfaces/cpgeo_constraints.h"

#include <types/triangle_mesh.h>

#include <array>
#include <memory>
#include <vector>

namespace morphopt
{
    /// Closed triangular control surface with a shared CPGEO symmetry group.
    class CPGEOSurface final : public ControlPointSurface
    {
    public:
        cpgeo::TriangleMesh m_initial;                    ///< Initial control mesh transferred to the model.
        std::vector<cpgeo::Index> m_fixed;                ///< Pinned control indices on both caps.
        std::vector<std::array<double, 4>> m_disks;       ///< Fixed cap centers and radii.
        std::vector<cpgeo::AffineTransform> m_generators; ///< Ordered mirror and rotation generators.

        /// Register a generator for the joint symmetry projection.
        ///
        /// @param[in] p_constraint Mirror or rotation acting on this surface.
        void add_constraint(const CPGEOSymmetryConstraint &p_constraint)
        {
            m_generators.push_back(p_constraint.m_transform);
        }

        /// Define a spherical control surface without end caps.
        ///
        /// @param[in] p_name Part-local name in surface order.
        /// @param[in] p_updatable Include control points in shape updates.
        /// @param[in] p_radius Initial radius.
        /// @param[in] p_seed Target spacing of control points.
        /// @param[in] p_location Center of the sphere.
        /// @return Spherical surface ready for registration.
        [[nodiscard]] static std::unique_ptr<CPGEOSurface> initialize_sphere(const std::string &p_name,
                                                                             bool p_updatable, double p_radius,
                                                                             double p_seed,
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
        /// @return Cylindrical surface ready for registration.
        [[nodiscard]] static std::unique_ptr<CPGEOSurface> initialize_cylinder(const std::string &p_name,
                                                                               bool p_updatable, double p_radius,
                                                                               double p_length, double p_seed,
                                                                               std::array<double, 3> p_location,
                                                                               double p_perturbation, bool p_fixed);

    private:
        using ControlPointSurface::ControlPointSurface;
    };
}
