#include "optcore/modelparams/fea/reference_point.h"

#include <assembly/reference_point.h>

namespace morphopt
{
    ReferencePoint::ReferencePoint(std::string p_name, std::array<double, 3> p_rp_location, bool p_sensitivity)
        : BaseFEAComponent(std::move(p_name)), m_rp_location(p_rp_location), m_sensitivity(p_sensitivity)
    {
    }

    at::Tensor ReferencePoint::obtain_design_sensitivity_vars() const
    {
        return m_sensitivity ? at::tensor(m_rp_location, at::kDouble) : at::Tensor{};
    }

    void ReferencePoint::modify_assembly(const at::Tensor &p_design, torchfea::AssemblyDefinition &p_model) const
    {
        p_model.set_reference_point(
            std::make_shared<torchfea::ReferencePointDefinition>(torchfea::ReferencePointParameters(p_design)), m_name);
    }

    void ReferencePoint::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_reference_point(torchfea::ReferencePointDefinition(torchfea::ReferencePointParameters(
                                                      at::tensor(this->m_rp_location, at::kDouble))),
                                                  this->m_name);
    }
}
