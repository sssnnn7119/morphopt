#include "shapeopt/surfaces/cpgeo_constraints.h"

#include "utils/validation.h"

namespace morphopt
{
    CPGEOMirrorConstraint::CPGEOMirrorConstraint(const std::string &p_plane, double p_offset)
    {
        detail::require(p_plane == "xz" || p_plane == "xy" || p_plane == "yz", "Invalid CPGEO mirror");
        using cpgeo::api::Axis;
        const auto axis = p_plane == "yz" ? Axis::x : p_plane == "xz" ? Axis::y : Axis::z;
        m_transform = cpgeo::api::symmetry_mirror(axis, p_offset);
    }

    CPGEORotationalSymmetryConstraint::CPGEORotationalSymmetryConstraint(std::array<double, 3> p_axis, int p_order,
                                                                         std::array<double, 3> p_center)
    {
        detail::require(p_order >= 2, "Rotation order must be at least two");
        m_transform = cpgeo::api::symmetry_rotation(p_axis, p_order, p_center);
    }
}
