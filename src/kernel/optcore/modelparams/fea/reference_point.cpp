#include "optcore/modelparams/fea/reference_point.h"

#include "utils/tensor.h"

namespace morphopt
{
    ReferencePoint::ReferencePoint(std::string p_name, std::array<double, 3> p_rp_location, bool p_sensitivity)
        : FEAComponent(std::move(p_name),
                       torchfea::api::ReferencePointDefinition(torchfea::api::Tensor(p_rp_location, {3}))),
          m_sensitivity(p_sensitivity)
    {
    }

    at::Tensor ReferencePoint::obtain_design_sensitivity_vars() const
    {
        return this->m_sensitivity ? to_aten(this->m_definition.get_node()) : at::Tensor{};
    }

    torchfea::api::AssemblyDefinition ReferencePoint::modify_assembly(const at::Tensor &p_design,
                                                                      torchfea::api::AssemblyDefinition p_model) const
    {
        p_model.set_reference_point(this->m_name, torchfea::api::ReferencePointDefinition(to_torchfea(p_design)));
        return p_model;
    }
}
