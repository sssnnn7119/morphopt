#pragma once

#include <string>
#include <variant>

namespace morphopt
{
    /// Reflect the control net across y = 0 or z = offset.
    struct BspMirrorConstraint
    {
        std::string m_plane = "xz"; ///< Coordinate plane, xz or xy.
        double m_offset = 0;        ///< Axial displacement of the xy plane.
    };

    /// Reflect the control net about its axial midpoint.
    struct BspZMirrorConstraint
    {
    };

    /// Couple opposite axial rows with a circumferential reflection.
    struct BspZAntisymmetryConstraint
    {
    };

    /// Repeat one axial block between the fixed end regions.
    struct BspZPeriodicityConstraint
    {
        int m_periods = 2; ///< Number of translated axial blocks.
    };

    /// Copy one sector around the global z axis.
    struct BspRotationalSymmetryConstraint
    {
        int m_order = 2; ///< Number of angular sectors.
    };

    using BspConstraint = std::variant<BspMirrorConstraint, BspZMirrorConstraint, BspZAntisymmetryConstraint,
                                       BspZPeriodicityConstraint, BspRotationalSymmetryConstraint>;
}
