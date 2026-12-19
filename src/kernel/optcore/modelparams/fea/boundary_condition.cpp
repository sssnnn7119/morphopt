#include "optcore/modelparams/fea/boundary_condition.h"

#include "optcore/modelparams/geometry.h"

namespace morphopt
{
    BoundaryCondition::BoundaryCondition(std::string p_name, std::string p_instance_name, std::string p_set_nodes_name,
                                         std::vector<int64_t> p_index_dof)
        : FEAComponent(std::move(p_name), {}, std::move(p_instance_name), std::move(p_set_nodes_name),
                       std::move(p_index_dof))
    {
        detail::require(!this->m_definition->m_components.empty(), "Missing index_dof");
        for (auto dof : this->m_definition->m_components)
        {
            detail::require(dof >= 0 && dof <= 2, "Invalid index_dof");
        }
    }

    void BoundaryCondition::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &part = p_geometry.part_for_instance(this->m_definition->m_instance_name);
        detail::require(part.m_node_sets.contains(this->m_definition->m_node_set_name),
                        "Unknown node set for " + this->m_name);
    }

    ReferencePointBoundaryCondition::ReferencePointBoundaryCondition(std::string p_name, std::string p_rp_name,
                                                                     std::vector<int64_t> p_index_dof)
        : FEAComponent(std::move(p_name), {}, std::move(p_rp_name), std::move(p_index_dof))
    {
        detail::require(!this->m_definition->m_components.empty(), "Missing index_dof");
        for (auto dof : this->m_definition->m_components)
        {
            detail::require(dof >= 0 && dof <= 5, "Invalid reference point index_dof");
        }
    }
}
