#include "optcore/modelparams/fea/pressure.h"

#include <pybind11/stl.h>

namespace morphopt
{
    Pressure::Pressure(const Json &p_node, const GeometryParams &p_geometry)
        : BaseFEAComponent(p_node, 1), m_instance_name(detail::text(p_node.at("params"), "instance_name")),
          m_surface_name(detail::text(p_node.at("params"), "surface_name"))
    {
        const auto &part = p_geometry.part_for_instance(this->m_instance_name);
        detail::require(part.m_surface_sets.contains(this->m_surface_name), "Unknown surface for " + this->m_name);
    }

    void Pressure::modify_fea(const pybind11::object &p_fe) const
    {
        const auto torchfea = pybind11::module_::import("torchfea");
        p_fe.attr("definition")
            .attr("add_load")(torchfea.attr("PressureDefinition")(this->m_instance_name, this->m_surface_name),
                              this->m_name);
    }

    pybind11::object Pressure::load_parameters(const std::vector<double> &p_values) const
    {
        return pybind11::module_::import("torchfea").attr("PressureParameters")(p_values.at(0));
    }
}
