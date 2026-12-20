#include "optcore/modelparams/materials/homogeneous_material.h"

#include "utils/validation.h"

namespace morphopt
{
    at::Tensor HomogeneousMaterial::obtain_design_sensitivity_vars() const
    {
        return m_sensitivity ? MaterialModels::parameters(m_material_parameters) : at::Tensor{};
    }

    torchfea::api::AssemblyDefinition HomogeneousMaterial::modify_assembly(
        const at::Tensor &p_design, torchfea::api::AssemblyDefinition p_model) const
    {
        auto part = p_model.get_part(this->m_part_name);
        const auto law = MaterialModels::create_material(this->m_material_parameters, p_design);
        const auto count = part.get_element_count();
        bool assigned = false;
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto name = part.get_element_name(i);
            if (this->m_elementname.empty() || name == this->m_elementname)
            {
                part.set_element(name, replace_material(part.get_element(name), law));
                assigned = true;
            }
        }
        detail::require(assigned, "Unknown material target: " + this->m_part_name + "/" + this->m_elementname);
        p_model.set_part(this->m_part_name, part);
        return p_model;
    }
}
