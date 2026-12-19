#pragma once

#include "optcore/modelparams/fea/base_component.h"

namespace morphopt
{
    /// Cartesian force applied to a reference point.
    class ConcentratedForce : public ReferencePointComponent
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name Target reference point.
        ConcentratedForce(std::string p_name, std::string p_rp_name);

        /// Register the load on the target assembly.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the load for one step.
        ///
        /// @param[in] p_values XYZ force components.
        /// @return TorchFEA parameters in solver order.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };

    /// Cartesian moment applied to a reference point.
    class ConcentratedMoment : public ReferencePointComponent
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name Target reference point.
        ConcentratedMoment(std::string p_name, std::string p_rp_name);

        /// Register the load on the target assembly.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the load for one step.
        ///
        /// @param[in] p_values XYZ moment components.
        /// @return TorchFEA parameters in solver order.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };
}
