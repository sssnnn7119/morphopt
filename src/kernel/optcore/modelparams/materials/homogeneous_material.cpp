#include "optcore/modelparams/materials/homogeneous_material.h"

#include <part/elements/dimension3/c3d4.h>
#include <part/elements/materials/neo_hookean_lnj.h>

namespace morphopt
{
    at::Tensor HomogeneousMaterial::obtain_design_sensitivity_vars() const
    {
        if (!m_sensitivity)
        {
            return {};
        }
        return at::tensor({m_material_parameters.m_mu, m_material_parameters.m_kappa}, at::kDouble);
    }

    void HomogeneousMaterial::set_materials(torchfea::FEAController &p_fe) const
    {
        modify_assembly(at::tensor({m_material_parameters.m_mu, m_material_parameters.m_kappa}, at::kDouble),
                        p_fe.get_definition());
    }

    void HomogeneousMaterial::modify_assembly(const at::Tensor &p_design, torchfea::AssemblyDefinition &p_model) const
    {
        auto part = std::make_shared<torchfea::PartDefinition>(*p_model.get_parts().at(m_part_name));
        auto law = std::make_shared<torchfea::NeoHookeanLnJDefinition>(
            torchfea::NeoHookeanLnJParameters(p_design[0], p_design[1]));
        auto block = std::make_shared<torchfea::C3D4Definition>(part->get_elements().at("C3D4")->m_elems, law);
        part->set_element(std::move(block), "C3D4");
        p_model.set_part(std::move(part), m_part_name);
    }
}
