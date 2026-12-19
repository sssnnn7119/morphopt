#include "shapeopt/surfaces/cpgeo_constraints.h"

namespace morphopt
{
    CPGEOMirrorConstraint::CPGEOMirrorConstraint(const Json &p_mirror, std::size_t p_surface_count)
    {
        using namespace detail;
        const auto &index = p_mirror.at("surface_index");
        const auto &params = p_mirror.at("params");
        this->m_plane = text(params, "plane");
        require(text(p_mirror, "type") == "CPGEOMirror" && index.is_number_unsigned() && index < p_surface_count &&
                    (this->m_plane == "xz" || this->m_plane == "xy" || this->m_plane == "yz") &&
                    params.at("offset").is_number(),
                "Invalid CPGEO mirror");
        this->m_surface_index = index.get<std::size_t>();
        this->m_offset = params.at("offset").get<double>();
    }
}
