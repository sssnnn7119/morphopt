#pragma once

#include <types/coordinates.h>

#include <array>
#include <string>

namespace morphopt
{
    /// One generator of a finite symmetry group on a control surface.
    struct CPGEOSymmetryConstraint
    {
        cpgeo::AffineTransform m_transform; ///< Row-major 3 by 4 affine transform.
    };

    /// Reflection about a coordinate plane.
    struct CPGEOMirrorConstraint : CPGEOSymmetryConstraint
    {
        /// Build a mirror generator.
        ///
        /// @param[in] p_plane Coordinate plane.
        /// @param[in] p_offset Normal offset.
        CPGEOMirrorConstraint(const std::string &p_plane, double p_offset);
    };

    /// Cyclic symmetry around a physical axis.
    struct CPGEORotationalSymmetryConstraint : CPGEOSymmetryConstraint
    {
        /// Build one positive rotation step.
        ///
        /// @param[in] p_axis Nonzero physical axis direction.
        /// @param[in] p_order Number of equal sectors.
        /// @param[in] p_center Point on the rotation axis.
        CPGEORotationalSymmetryConstraint(std::array<double, 3> p_axis, int p_order,
                                          std::array<double, 3> p_center = {});
    };
}
