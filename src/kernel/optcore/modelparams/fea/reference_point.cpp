#include "optcore/modelparams/fea/reference_point.h"

#include <assembly/reference_point.h>

namespace morphopt
{
    ReferencePoint::ReferencePoint(const Json &p_node)
        : BaseFEAComponent(p_node), m_rp_location(detail::xyz(p_node.at("params"), "rp_location"))
    {
    }

    void ReferencePoint::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_reference_point(torchfea::ReferencePointDefinition(torchfea::ReferencePointParameters(
                                                      at::tensor(this->m_rp_location, at::kDouble))),
                                                  this->m_name);
    }
}
