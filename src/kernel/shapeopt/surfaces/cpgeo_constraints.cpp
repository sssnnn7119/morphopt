#include "shapeopt/surfaces/cpgeo_constraints.h"

namespace morphopt
{
    CPGEOMirrorConstraint::CPGEOMirrorConstraint(std::size_t p_index, std::string p_plane, double p_offset)
        : m_surface_index(p_index), m_plane(std::move(p_plane)), m_offset(p_offset)
    {
        detail::require(m_plane == "xz" || m_plane == "xy" || m_plane == "yz", "Invalid CPGEO mirror");
    }
}
