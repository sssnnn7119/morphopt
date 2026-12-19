#pragma once

#include <array>
#include <cstddef>
#include <string>

namespace morphopt
{
    /// One generator of a finite symmetry group on a control surface.
    struct CPGEOSymmetryConstraint
    {
        std::size_t m_surface_index;        ///< Index on the boundary part.
        std::array<double, 16> m_transform; ///< Row-major homogeneous transform.
    };

    /// Reflection about a coordinate plane.
    struct CPGEOMirrorConstraint : CPGEOSymmetryConstraint
    {
        /// Build a mirror generator.
        ///
        /// @param[in] p_index Surface index.
        /// @param[in] p_plane Coordinate plane.
        /// @param[in] p_offset Normal offset.
        CPGEOMirrorConstraint(std::size_t p_index, const std::string &p_plane, double p_offset);
    };

    /// Cyclic symmetry around a physical axis.
    struct CPGEORotationalSymmetryConstraint : CPGEOSymmetryConstraint
    {
        /// Build one positive rotation step.
        ///
        /// @param[in] p_index Surface index.
        /// @param[in] p_axis Nonzero physical axis direction.
        /// @param[in] p_order Number of equal sectors.
        /// @param[in] p_center Point on the rotation axis.
        CPGEORotationalSymmetryConstraint(std::size_t p_index, std::array<double, 3> p_axis, int p_order,
                                          std::array<double, 3> p_center = {});
    };
}
