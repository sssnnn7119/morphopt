#include "optcore/modelparams/fea/base_component.h"

#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/feaparams.h"

namespace morphopt
{
    void BaseFEAComponent::require_reference_point(const FEAParams &p_fea, const std::string &p_name) const
    {
        detail::require(p_fea.has_interface<ReferencePoint>(p_name), "Unknown reference point for " + this->m_name);
    }
}
