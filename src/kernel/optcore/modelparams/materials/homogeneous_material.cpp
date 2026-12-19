#include "optcore/modelparams/materials/homogeneous_material.h"

#include <part/elements/dimension3/c3d4.h>
#include <part/elements/materials/neo_hookean_lnj.h>

namespace morphopt
{
    void HomogeneousMaterial::set_materials(torchfea::FEAController &p_fe) const
    {
        auto &definition = p_fe.get_definition();
        auto part = std::make_shared<torchfea::PartDefinition>(*definition.get_parts().at(this->m_part_name));
        const auto &params = this->m_material_parameters;
        auto law = std::make_shared<torchfea::NeoHookeanLnJDefinition>(torchfea::NeoHookeanLnJParameters(
            at::scalar_tensor(params.m_mu, at::kDouble), at::scalar_tensor(params.m_kappa, at::kDouble)));
        auto block = std::make_shared<torchfea::C3D4Definition>(part->get_elements().at("C3D4")->m_elems, law);
        part->set_element(std::move(block), "C3D4");
        definition.set_part(std::move(part), this->m_part_name);
    }
}
