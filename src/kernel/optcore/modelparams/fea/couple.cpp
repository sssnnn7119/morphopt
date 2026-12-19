#include "optcore/modelparams/fea/couple.h"

#include <pybind11/stl.h>

namespace morphopt
{
    Couple::Couple(const Json &p_node, const GeometryParams &p_geometry)
        : BaseFEAComponent(p_node), m_instance_name(detail::text(p_node.at("params"), "instance_name")),
          m_set_nodes_name(detail::text(p_node.at("params"), "set_nodes_name")),
          m_rp_name(detail::text(p_node.at("params"), "rp_name"))
    {
        const auto &part = p_geometry.part_for_instance(this->m_instance_name);
        detail::require(part.m_node_sets.contains(this->m_set_nodes_name), "Unknown node set for " + this->m_name);
    }

    void Couple::modify_fea(const pybind11::object &p_fe) const
    {
        const auto torchfea = pybind11::module_::import("torchfea");
        p_fe.attr("definition")
            .attr("add_constraint")(
                torchfea.attr("CoupleDefinition")(this->m_instance_name, this->m_set_nodes_name, this->m_rp_name),
                this->m_name);
    }
}
