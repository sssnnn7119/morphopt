#include "optcore/modelparams/fea/boundary_condition.h"

#include <assembly/boundarys/boundary_condition.h>
#include <assembly/boundarys/boundary_condition_rp.h>

namespace morphopt
{
    BoundaryCondition::BoundaryCondition(std::string p_name, std::string p_instance_name, std::string p_set_nodes_name,
                                         std::vector<int64_t> p_index_dof)
        : BaseFEAComponent(std::move(p_name)), m_instance_name(std::move(p_instance_name)),
          m_set_nodes_name(std::move(p_set_nodes_name)), m_index_dof(std::move(p_index_dof))
    {
        detail::require(!m_index_dof.empty(), "Missing index_dof");
        for (auto dof : m_index_dof)
        {
            detail::require(dof >= 0 && dof <= 2, "Invalid index_dof");
        }
    }

    void BoundaryCondition::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &part = p_geometry.part_for_instance(this->m_instance_name);
        detail::require(part.m_node_sets.contains(this->m_set_nodes_name), "Unknown node set for " + this->m_name);
    }

    void BoundaryCondition::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_boundary(
            torchfea::BoundaryConditionDefinition(this->m_instance_name, this->m_set_nodes_name, this->m_index_dof),
            this->m_name);
    }

    ReferencePointBoundaryCondition::ReferencePointBoundaryCondition(std::string p_name, std::string p_rp_name,
                                                                     std::vector<int64_t> p_index_dof)
        : ReferencePointComponent(std::move(p_name), std::move(p_rp_name)), m_index_dof(std::move(p_index_dof))
    {
        detail::require(!this->m_index_dof.empty(), "Missing index_dof");
        for (auto dof : this->m_index_dof)
        {
            detail::require(dof >= 0 && dof <= 5, "Invalid reference point index_dof");
        }
    }

    void ReferencePointBoundaryCondition::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_boundary(torchfea::BoundaryConditionRpDefinition(this->m_rp_name, this->m_index_dof),
                                           this->m_name);
    }
}
