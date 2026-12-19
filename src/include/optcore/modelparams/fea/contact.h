#pragma once

#include "optcore/modelparams/fea/base_component.h"
#include "optcore/modelparams/geometry.h"

#include <string>

namespace morphopt
{
    /// Self-contact on a named instance surface.
    class SelfContact : public BaseFEAComponent
    {
    public:
        std::string m_instance_name; ///< Assembly instance.
        std::string m_surface_name;  ///< Target surface.

        /// Read the SelfContact definition.
        ///
        /// @param[in] p_node Named FEA component node.
        /// @param[in] p_geometry Assembly used to resolve the target region.
        SelfContact(const Json &p_node, const GeometryParams &p_geometry);

        /// Register the SelfContact definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(const pybind11::object &p_fe) const override;

        /// Build the step parameters for this load.
        ///
        /// @param[in] p_values Step amplitudes in registration order.
        /// @return TorchFEA SelfContact parameters.
        pybind11::object load_parameters(const std::vector<double> &p_values) const override;
    };
}
