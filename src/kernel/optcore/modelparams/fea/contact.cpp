#include "optcore/modelparams/fea/contact.h"

#include <pybind11/stl.h>

namespace morphopt
{
    SelfContact::SelfContact(const Json &p_node, const GeometryParams &p_geometry)
        : BaseFEAComponent(p_node), m_instance_name(detail::text(p_node.at("params"), "instance_name")),
          m_surface_name(detail::text(p_node.at("params"), "surface_name"))
    {
        const auto &part = p_geometry.part_for_instance(this->m_instance_name);
        detail::require(part.m_surface_sets.contains(this->m_surface_name), "Unknown surface for " + this->m_name);
    }

    void SelfContact::modify_fea(const pybind11::object &p_fe) const
    {
        const auto torchfea = pybind11::module_::import("torchfea");
        p_fe.attr("definition")
            .attr("add_load")(torchfea.attr("ContactSelfDefinition")(this->m_instance_name, this->m_surface_name),
                              this->m_name);
    }

    pybind11::object SelfContact::load_parameters(const std::vector<double> &) const
    {
        return pybind11::module_::import("torchfea").attr("ContactSelfParameters")(1e-5, 40., -0.8, -0.85, 1.5, 0.9);
    }
}
