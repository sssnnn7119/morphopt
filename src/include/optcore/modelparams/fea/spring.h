#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <array>

namespace morphopt
{
    /// Axial spring between a reference point and a fixed anchor.
    class SpringToGround : public ReferencePointComponent
    {
    public:
        /// Task order [k, L0, Px, Py, Pz] selects these columns of TorchFEA's [k, Px, Py, Pz, L0].
        static constexpr std::array<int64_t, 5> m_jacobian_columns{0, 4, 1, 2, 3};

        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name Target reference point.
        SpringToGround(std::string p_name, std::string p_rp_name);

        /// Register the load on the target assembly.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the load for one step.
        ///
        /// @param[in] p_values Stiffness, rest length and XYZ anchor coordinates.
        /// @return TorchFEA parameters in solver order.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };

    /// Axial spring between two reference points.
    class SpringBetweenRPs : public ReferencePointPair
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name1 First reference point.
        /// @param[in] p_rp_name2 Second reference point.
        SpringBetweenRPs(std::string p_name, std::string p_rp_name1, std::string p_rp_name2);

        /// Register the load on the target assembly.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the load for one step.
        ///
        /// @param[in] p_values Stiffness and rest length.
        /// @return TorchFEA parameters in solver order.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };

    /// Penalty on a local generalized coordinate.
    class PenaltyDoF : public BaseFEAComponent
    {
    public:
        std::string m_obj_name; ///< Instance or reference point name.
        int64_t m_s;            ///< Zero-based local coordinate index.
        std::string m_obj_type; ///< Target kind, either instance, rp or auto.

        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_obj_name Instance or reference point name.
        /// @param[in] p_s Zero-based local coordinate index.
        /// @param[in] p_obj_type Target kind, either instance, rp or auto.
        PenaltyDoF(std::string p_name, std::string p_obj_name, int64_t p_s, std::string p_obj_type = "auto");

        /// Resolve the generalized coordinate owner.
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
        /// @param[in] p_values Penalty stiffness and target coordinate.
        /// @return TorchFEA parameters in solver order.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };
}
