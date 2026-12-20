#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <array>

namespace morphopt
{
    /// Rigid reference point in assembly coordinates.
    class ReferencePoint : public FEAComponent<torchfea::api::ReferencePointDefinition>, public DesignMapping
    {
    public:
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
        /// @param[in] p_model Local adjoint model.
        /// @return Assembly with the differentiable design applied.
        [[nodiscard]] torchfea::api::AssemblyDefinition modify_assembly(
            const at::Tensor &p_design, torchfea::api::AssemblyDefinition p_model) const override;
    };
}
