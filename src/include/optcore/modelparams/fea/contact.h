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

        /// Define a SelfContact component.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_instance_name Target assembly instance.
        /// @param[in] p_surface_name Target surface set.
        SelfContact(std::string p_name, std::string p_instance_name, std::string p_surface_name);

        /// Check the target set on the named instance.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        void validate(const GeometryParams &p_geometry) const override;

        /// Register the SelfContact definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the step parameters for this load.
        ///
        /// @param[in] p_values Step amplitudes in registration order.
        /// @return TorchFEA SelfContact parameters.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };
}
