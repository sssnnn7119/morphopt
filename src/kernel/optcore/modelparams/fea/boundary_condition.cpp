#include "optcore/modelparams/fea/boundary_condition.h"

#include "optcore/modelparams/geometry.h"
#include "utils/validation.h"

namespace morphopt
{
    using torchfea::api::BoundaryDefinition;

    BoundaryCondition::BoundaryCondition(std::string p_name, std::string p_instance_name, std::string p_set_nodes_name,
                                         std::vector<int64_t> p_index_dof)
        : FEAComponent(std::move(p_name),
                       BoundaryDefinition::boundary_condition(p_instance_name, p_set_nodes_name, p_index_dof))
    {
        detail::require(!p_index_dof.empty(), "Missing index_dof");
        for (auto dof : p_index_dof)
        {
            detail::require(dof >= 0 && dof <= 2, "Invalid index_dof");
        }
    }

    void BoundaryCondition::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &part = p_geometry.part_for_instance(this->m_definition.get_boundary_condition_instance_name());
        detail::require(part.m_node_sets.contains(this->m_definition.get_boundary_condition_node_set_name()),
                        "Unknown node set for " + this->m_name);
    }

    ReferencePointBoundaryCondition::ReferencePointBoundaryCondition(std::string p_name, std::string p_rp_name,
                                                                     std::vector<int64_t> p_index_dof)
        : FEAComponent(std::move(p_name), BoundaryDefinition::boundary_condition_rp(p_rp_name, p_index_dof),
                       {p_rp_name})
    {
        detail::require(!p_index_dof.empty(), "Missing index_dof");
        for (auto dof : p_index_dof)
        {
            detail::require(dof >= 0 && dof <= 5, "Invalid reference point index_dof");
        }
    }
}
