#include "shapeopt/surfaces/cpgeo_constraints.h"
#include "shapeopt/surfaces/control_mesh.h"

namespace morphopt
{
    CPGEOMirrorConstraint::CPGEOMirrorConstraint(std::size_t p_index, const std::string &p_plane, double p_offset)
        : CPGEOSymmetryConstraint{p_index, {}}
    {
        detail::require(p_plane == "xz" || p_plane == "xy" || p_plane == "yz", "Invalid CPGEO mirror");
        const auto axis = p_plane == "xz" ? CPGEO_AXIS_Y : p_plane == "xy" ? CPGEO_AXIS_Z : CPGEO_AXIS_X;
        check_cpgeo(cpgeo_symmetry_mirror_axis(axis, p_offset, this->m_transform.data()), "mirror");
    }

    CPGEORotationalSymmetryConstraint::CPGEORotationalSymmetryConstraint(std::size_t p_index,
                                                                         std::array<double, 3> p_axis, int p_order,
                                                                         std::array<double, 3> p_center)
        : CPGEOSymmetryConstraint{p_index, {}}
    {
        detail::require(p_order >= 2, "Rotation order must be at least two");
        check_cpgeo(cpgeo_symmetry_rotation(p_axis.data(), p_center.data(), p_order, this->m_transform.data()),
                    "rotation");
    }
}
