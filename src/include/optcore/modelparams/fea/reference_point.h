#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <array>

namespace morphopt
{
    /// Rigid reference point in assembly coordinates.
    class ReferencePoint : public BaseFEAComponent
    {
    public:
        std::array<double, 3> m_rp_location; ///< XYZ coordinates in model units.

        bool m_sensitivity; ///< Include this component in sensitivity analysis.

        /// Define a ReferencePoint component.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_location Initial reference point position.
        /// @param[in] p_sensitivity Include the location in the design.
        ReferencePoint(std::string p_name, std::array<double, 3> p_rp_location, bool p_sensitivity = false);

        /// Read design coordinates at the current equilibrium.
        /// @return Active parameters in component order.
        at::Tensor obtain_design_sensitivity_vars() const override;

        /// Reconnect this component to the differentiable design.
        /// @param[in] p_design Current component coordinates.
        /// @param[in,out] p_model Local adjoint model.
        void modify_assembly(const at::Tensor &p_design, torchfea::AssemblyDefinition &p_model) const override;

        /// Register the ReferencePoint definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;
    };
}
