#pragma once

#include "optcore/modelparams/fea/base_component.h"

namespace morphopt
{
    /// Spherical joint at a common connection point.
    class SphericalJoint : public ReferencePointPair
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name1 First reference point.
        /// @param[in] p_rp_name2 Second reference point.
        SphericalJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2);

        /// Register the load on the target assembly.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the load for one step.
        ///
        /// @param[in] p_values Stiffness and XYZ connection coordinates.
        /// @return TorchFEA parameters in solver order.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };

    /// Joint with one permitted direction of relative motion.
    class SingleDoFJoint : public ReferencePointPair
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name1 First reference point.
        /// @param[in] p_rp_name2 Second reference point.
        SingleDoFJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2);

        /// Register the load on the target assembly.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the load for one step.
        ///
        /// @param[in] p_values Stiffness, XYZ connection coordinates and six motion components.
        /// @return TorchFEA parameters in solver order.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };
}
