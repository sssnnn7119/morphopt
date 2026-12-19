#pragma once

#include "optcore/modelparams/fea/base_component.h"
#include "optcore/modelparams/geometry.h"

#include <string>

namespace morphopt
{
    /// Pressure on a named instance surface.
    class Pressure : public BaseFEAComponent
    {
    public:
        std::string m_instance_name; ///< Assembly instance.
        std::string m_surface_name;  ///< Target surface.

        /// Read the Pressure definition.
        ///
        /// @param[in] p_node Named FEA component node.
        /// @param[in] p_geometry Assembly used to resolve the target region.
        Pressure(const Json &p_node, const GeometryParams &p_geometry);

        /// Register the Pressure definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the step parameters for this load.
        ///
        /// @param[in] p_values Step amplitudes in registration order.
        /// @return TorchFEA Pressure parameters.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };
}
