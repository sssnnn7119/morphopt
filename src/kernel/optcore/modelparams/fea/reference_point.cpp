#include "optcore/modelparams/fea/reference_point.h"

#include <pybind11/stl.h>

namespace morphopt
{
    ReferencePoint::ReferencePoint(const Json &p_node)
        : BaseFEAComponent(p_node), m_rp_location(detail::xyz(p_node.at("params"), "rp_location"))
    {
    }

    void ReferencePoint::modify_fea(const pybind11::object &p_fe) const
    {
        const auto torchfea = pybind11::module_::import("torchfea");
        p_fe.attr("definition")
            .attr("add_reference_point")(torchfea.attr("ReferencePointDefinition")(
                                             torchfea.attr("ReferencePointParameters")(this->m_rp_location)),
                                         this->m_name);
    }
}
