#pragma once

#include "optcore/modelparams/materials/base_material.h"

namespace morphopt
{
    /// One constitutive model applied uniformly to a part or a named element block.
    class HomogeneousMaterial : public BaseMaterial
    {
    public:
        bool m_sensitivity; ///< Include this component in sensitivity analysis.

        /// Define a uniform material.
        ///
        /// @param[in] p_name Registered material name.
        /// @param[in] p_part Target part name.
        /// @param[in] p_model Elastic moduli in model stress units.
        /// @param[in] p_density Mass per unit volume.
        /// @param[in] p_sensitivity Include constitutive parameters in the design.
        /// @param[in] p_elementname Optional target element block.
        HomogeneousMaterial(std::string p_name, std::string p_part, MaterialModels::MaterialParameters p_model,
                            double p_density, bool p_sensitivity = false, std::string p_elementname = {})
            : BaseMaterial(std::move(p_name), std::move(p_part), std::move(p_model), p_density,
                           std::move(p_elementname)),
              m_sensitivity(p_sensitivity)
        {
        }

        /// Read design coordinates at the current equilibrium.
        /// @return Active parameters in component order.
        at::Tensor obtain_design_sensitivity_vars() const override;

        /// Assign the constitutive law to the selected element blocks.
        ///
        /// @param[in] p_design Differentiable parameters or an undefined tensor for the stored values.
        /// @param[in] p_model Assembly definition receiving the material.
        /// @return Assembly with the differentiable design applied.
        [[nodiscard]] torchfea::api::AssemblyDefinition modify_assembly(
            const at::Tensor &p_design, torchfea::api::AssemblyDefinition p_model) const override;
    };
}
