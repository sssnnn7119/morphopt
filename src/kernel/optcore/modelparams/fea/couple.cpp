#include "optcore/modelparams/fea/couple.h"

#include <assembly/constraints/couple.h>

namespace morphopt
{
    Couple::Couple(std::string p_name, std::string p_instance_name, std::string p_set_nodes_name, std::string p_rp_name)
        : ReferencePointComponent(std::move(p_name), std::move(p_rp_name)), m_instance_name(std::move(p_instance_name)),
          m_set_nodes_name(std::move(p_set_nodes_name))
    {
    }

    void Couple::validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const
    {
        ReferencePointComponent::validate(p_geometry, p_fea);
        const auto &part = p_geometry.part_for_instance(this->m_instance_name);
        detail::require(part.m_node_sets.contains(this->m_set_nodes_name), "Unknown node set for " + this->m_name);
    }

    void Couple::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_constraint(
            torchfea::CoupleDefinition(this->m_instance_name, this->m_set_nodes_name, this->m_rp_name), this->m_name);
    }
}
