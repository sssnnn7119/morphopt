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

        /// Reconnect this component to the differentiable design.
        /// @param[in] p_design Current component coordinates.
        /// @param[in,out] p_model Local adjoint model.
        void modify_assembly(const at::Tensor &p_design, torchfea::AssemblyDefinition &p_model) const override;

        /// Assign the constitutive model before controller initialization.
        ///
        /// @param[in,out] p_fe TorchFEA controller with registered parts.
        void set_materials(torchfea::FEAController &p_fe) const override;
    };
}
