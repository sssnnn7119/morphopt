#include "optcore/modelparams/fea/boundary_condition.h"

#include <pybind11/stl.h>

namespace morphopt
{
    BoundaryCondition::BoundaryCondition(const Json &p_node, const GeometryParams &p_geometry)
        : BaseFEAComponent(p_node), m_instance_name(detail::text(p_node.at("params"), "instance_name")),
          m_set_nodes_name(detail::text(p_node.at("params"), "set_nodes_name"))
    {
        const auto &part = p_geometry.part_for_instance(this->m_instance_name);
        detail::require(part.m_node_sets.contains(this->m_set_nodes_name), "Unknown node set for " + this->m_name);
        const auto &dofs = p_node.at("params").at("index_dof");
        detail::require(dofs.is_array() && !dofs.empty(), "Missing index_dof");
        for (const auto &dof : dofs)
        {
            detail::require(dof.is_number_integer() && dof >= 0 && dof <= 2, "Invalid index_dof");
            this->m_index_dof.push_back(dof.get<int>());
        }
    }

    void BoundaryCondition::modify_fea(const pybind11::object &p_fe) const
    {
        const auto torchfea = pybind11::module_::import("torchfea");
        p_fe.attr("definition")
            .attr("add_boundary")(torchfea.attr("BoundaryConditionDefinition")(
                                      this->m_instance_name, this->m_set_nodes_name, this->m_index_dof),
                                  this->m_name);
    }
}
