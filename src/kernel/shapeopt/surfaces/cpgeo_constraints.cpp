#include "shapeopt/surfaces/cpgeo_constraints.h"
#include "optcore/validation.h"

#include <utils/symmetry_generators.h>

namespace morphopt
{
    CPGEOMirrorConstraint::CPGEOMirrorConstraint(const std::string &p_plane, double p_offset)
    {
        detail::require(p_plane == "xz" || p_plane == "xy" || p_plane == "yz", "Invalid CPGEO mirror");
        const auto axis = p_plane == "yz" ? 0 : p_plane == "xz" ? 1 : 2;
        m_transform = cpgeo::utils::symmetry_mirror_axis(axis, p_offset);
    }

    CPGEORotationalSymmetryConstraint::CPGEORotationalSymmetryConstraint(std::array<double, 3> p_axis, int p_order,
                                                                         std::array<double, 3> p_center)
    {
        detail::require(p_order >= 2, "Rotation order must be at least two");
        m_transform = cpgeo::utils::symmetry_rotation(p_axis, p_center, p_order);
    }
}
