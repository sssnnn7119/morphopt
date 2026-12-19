#include "optcore/modelparams/materials/homogeneous_material.h"

#include <part/elements/dimension3/element_3d.h>

namespace morphopt
{
    at::Tensor HomogeneousMaterial::obtain_design_sensitivity_vars() const
    {
        return m_sensitivity ? MaterialModels::parameters(m_material_parameters) : at::Tensor{};
    }

    void HomogeneousMaterial::set_materials(torchfea::FEAController &p_fe) const
    {
        modify_assembly({}, p_fe.get_definition());
    }

    void HomogeneousMaterial::modify_assembly(const at::Tensor &p_design, torchfea::AssemblyDefinition &p_model) const
    {
        const auto &source = *p_model.get_parts().at(m_part_name);
        const auto &blocks = source.get_elements();
        detail::require(!blocks.empty() && (m_elementname.empty() || blocks.contains(m_elementname)),
                        "Unknown material target: " + m_part_name + "/" + m_elementname);
        auto part = std::make_shared<torchfea::PartDefinition>(source);
        const auto law = MaterialModels::create_material(m_material_parameters, p_design);
        for (const auto &[name, block] : blocks)
        {
            if (m_elementname.empty() || name == m_elementname)
            {
                part->set_element(replace_material(*block, law), name);
            }
        }
        p_model.set_part(std::move(part), m_part_name);
    }
}
