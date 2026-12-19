#pragma once

#include "optcore/modelparams/fea/base_component.h"

namespace morphopt
{
    /// Body force density applied to an element block.
    class BodyForce : public BaseFEAComponent
    {
    public:
        std::string m_instance_name; ///< Assembly instance.
        std::string m_element_name;  ///< Target element block.

        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_instance_name Assembly instance.
        /// @param[in] p_element_name Target element block.
        BodyForce(std::string p_name, std::string p_instance_name, std::string p_element_name);

        /// Resolve the instance before constructing the assembly.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const override;

        /// Register the load on the target assembly.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the load for one step.
        ///
        /// @param[in] p_values Force per unit volume in XYZ order.
        /// @return TorchFEA parameters in solver order.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };
}
