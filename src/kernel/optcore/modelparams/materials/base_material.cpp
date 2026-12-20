#include "optcore/modelparams/materials/base_material.h"

#include "utils/tensor.h"
#include "utils/validation.h"

namespace morphopt
{
    BaseMaterial::BaseMaterial(std::string p_name, std::string p_part, MaterialModels::MaterialParameters p_model,
                               double p_density, std::string p_elementname)
        : BaseModelComponent(std::move(p_name)), m_part_name(std::move(p_part)),
          m_material_parameters(std::move(p_model)), m_density(p_density), m_elementname(std::move(p_elementname))
    {
        detail::require(p_density > 0, "Invalid material density");
    }

    torchfea::api::ElementDefinition BaseMaterial::replace_material(const torchfea::api::ElementDefinition &p_block,
                                                                    const torchfea::api::MaterialDefinition &p_law,
                                                                    const std::string &p_name)
    {
        auto block = copy_mesh(p_block);
        block.add_material(p_law, p_name);
        return block;
    }

    torchfea::api::ElementDefinition BaseMaterial::copy_mesh(const torchfea::api::ElementDefinition &p_block)
    {
        using torchfea::api::ElementDefinition;
        const auto connectivity = to_aten(p_block.get_connectivity());
        const std::span rows(connectivity.const_data_ptr<int64_t>(), static_cast<std::size_t>(connectivity.numel()));
        auto block = [&]()
        {
            const auto type = p_block.get_type();
            if (type == "C3D4")
            {
                return ElementDefinition::c3d4(rows);
            }
            if (type == "C3D6")
            {
                return ElementDefinition::c3d6(rows);
            }
            if (type == "C3D8")
            {
                return ElementDefinition::c3d8(rows);
            }
            if (type == "C3D10")
            {
                return ElementDefinition::c3d10(rows);
            }
            if (type == "C3D15")
            {
                return ElementDefinition::c3d15(rows);
            }
            if (type == "C3D20")
            {
                return ElementDefinition::c3d20(rows);
            }
            throw std::invalid_argument("Unsupported solid element: " + type);
        }();
        for (std::size_t i = 0; i < p_block.get_energy_count(); ++i)
        {
            const auto name = p_block.get_energy_name(i);
            block.add_energy(p_block.get_energy(name), name);
        }
        return block;
    }
}
