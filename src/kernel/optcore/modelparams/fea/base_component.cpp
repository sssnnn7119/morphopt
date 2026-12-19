#include "optcore/modelparams/fea/base_component.h"

#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/feaparams.h"

namespace morphopt
{
    void ReferencePointComponent::validate(const GeometryParams &, const FEAParams &p_fea) const
    {
        detail::require(p_fea.has_interface<ReferencePoint>(this->m_rp_name),
                        "Unknown reference point for " + this->m_name);
    }

    void ReferencePointPair::validate(const GeometryParams &, const FEAParams &p_fea) const
    {
        detail::require(p_fea.has_interface<ReferencePoint>(this->m_rp_name1) &&
                            p_fea.has_interface<ReferencePoint>(this->m_rp_name2),
                        "Unknown reference point for " + this->m_name);
    }
}
