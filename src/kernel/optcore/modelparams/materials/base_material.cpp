#include "optcore/modelparams/materials/base_material.h"

#include <part/elements/dimension3/c3d4.h>
#include <part/elements/dimension3/c3d6.h>
#include <part/elements/dimension3/c3d8.h>
#include <part/elements/dimension3/c3d10.h>
#include <part/elements/dimension3/c3d15.h>
#include <part/elements/dimension3/c3d20.h>

namespace morphopt
{
    BaseMaterial::BaseMaterial(std::string p_name, std::string p_part, MaterialModels::MaterialParameters p_model,
                               double p_density, std::string p_elementname)
        : BaseModelComponent(std::move(p_name)), m_part_name(std::move(p_part)),
          m_material_parameters(std::move(p_model)), m_density(p_density), m_elementname(std::move(p_elementname))
    {
        detail::require(p_density > 0, "Invalid material density");
    }

    std::shared_ptr<torchfea::Element3DDefinition> BaseMaterial::replace_material(
        const torchfea::ElementDefinition &p_block, const std::shared_ptr<torchfea::MaterialDefinition> &p_law)
    {
        using namespace torchfea;
        std::shared_ptr<Element3DDefinition> block;
        const auto type = p_block.get_type();
        if (type == C3D4Definition::m_type)
        {
            block = std::make_shared<C3D4Definition>(p_block.m_elems, p_law);
        }
        else if (type == C3D6Definition::m_type)
        {
            block = std::make_shared<C3D6Definition>(p_block.m_elems, p_law);
        }
        else if (type == C3D8Definition::m_type)
        {
            block = std::make_shared<C3D8Definition>(p_block.m_elems, p_law);
        }
        else if (type == C3D10Definition::m_type)
        {
            block = std::make_shared<C3D10Definition>(p_block.m_elems, p_law);
        }
        else if (type == C3D15Definition::m_type)
        {
            block = std::make_shared<C3D15Definition>(p_block.m_elems, p_law);
        }
        else if (type == C3D20Definition::m_type)
        {
            block = std::make_shared<C3D20Definition>(p_block.m_elems, p_law);
        }
        else
        {
            throw std::invalid_argument("Unsupported solid element: " + std::string(type));
        }
        for (const auto &[name, energy] : dynamic_cast<const Element3DDefinition &>(p_block).get_energies())
        {
            block->add_energy(energy, name);
        }
        return block;
    }
}
