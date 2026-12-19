#include "optcore/modelparams/fea/reference_point.h"

namespace morphopt
{
    ReferencePoint::ReferencePoint(std::string p_name, std::array<double, 3> p_rp_location, bool p_sensitivity)
        : FEAComponent(std::move(p_name), {},
                       torchfea::ReferencePointParameters(at::tensor(p_rp_location, at::kDouble))),
          m_sensitivity(p_sensitivity)
    {
    }

    at::Tensor ReferencePoint::obtain_design_sensitivity_vars() const
    {
        return this->m_sensitivity ? this->m_definition->m_parameters.m_node.clone() : at::Tensor{};
    }

    void ReferencePoint::modify_assembly(const at::Tensor &p_design, torchfea::AssemblyDefinition &p_model) const
    {
        p_model.set_reference_point(
            std::make_shared<torchfea::ReferencePointDefinition>(torchfea::ReferencePointParameters(p_design)),
            this->m_name);
    }
}
