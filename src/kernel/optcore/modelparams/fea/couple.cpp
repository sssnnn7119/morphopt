#include "optcore/modelparams/fea/couple.h"

#include "optcore/modelparams/geometry.h"
#include "utils/validation.h"

namespace morphopt
{
    Couple::Couple(std::string p_name, std::string p_instance_name, std::string p_set_nodes_name, std::string p_rp_name)
        : FEAComponent(std::move(p_name),
                       torchfea::api::ConstraintDefinition::couple(p_instance_name, p_set_nodes_name, p_rp_name),
                       {p_rp_name})
    {
    }

    void Couple::validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const
    {
        FEAComponent::validate(p_geometry, p_fea);
        const auto &part = p_geometry.part_for_instance(this->m_definition.get_instance_name());
        detail::require(part.m_node_sets.contains(this->m_definition.get_node_set_name()),
                        "Unknown node set for " + this->m_name);
    }
}
