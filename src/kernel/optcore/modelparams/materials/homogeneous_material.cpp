#include "optcore/modelparams/materials/homogeneous_material.h"

#include <pybind11/pybind11.h>

namespace morphopt
{
    void HomogeneousMaterial::set_materials(const pybind11::object &p_fe) const
    {
        const auto torchfea = pybind11::module_::import("torchfea");
        const auto &params = this->m_material_parameters;
        auto law = torchfea.attr("NeoHookeanLnJDefinition")(
            torchfea.attr("NeoHookeanLnJParameters")(params.m_mu, params.m_kappa));
        auto elements =
            p_fe.attr("definition").attr("parts")[pybind11::str(this->m_part_name)].attr("get_element")("C3D4");
        elements.attr("set_materials")(law);
        elements.attr("density") = this->m_density;
    }
}
