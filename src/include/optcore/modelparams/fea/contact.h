#pragma once

#include "optcore/modelparams/fea/base_component.h"
#include "optcore/modelparams/geometry.h"

#include <string>

namespace morphopt
{
    /// Repulsive contact between two named surfaces.
    class Contact : public BaseFEAComponent
    {
    public:
        std::string m_instance_name1; ///< First assembly instance.
        std::string m_surface_name1;  ///< Surface on the first instance.
        std::string m_instance_name2; ///< Second assembly instance.
        std::string m_surface_name2;  ///< Surface on the second instance.
        double m_penalty_threshold_h; ///< Contact cutoff in model units.
        double m_penalty_distance_f;  ///< Distance scale of the repulsive force.
        double m_penalty_factor_f;    ///< Exponent of the penalty law.

        /// Define contact with shared penalty settings across all steps.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_instance_name1 First assembly instance.
        /// @param[in] p_surface_name1 First surface.
        /// @param[in] p_instance_name2 Second assembly instance.
        /// @param[in] p_surface_name2 Second surface.
        /// @param[in] p_penalty_threshold_h Interaction cutoff in model units.
        /// @param[in] p_penalty_distance_f Distance scale of the repulsive force.
        /// @param[in] p_penalty_factor_f Exponent of the penalty law.
        Contact(std::string p_name, std::string p_instance_name1, std::string p_surface_name1,
                std::string p_instance_name2, std::string p_surface_name2, double p_penalty_threshold_h = 3.,
                double p_penalty_distance_f = 1e-5, double p_penalty_factor_f = 40.);

        /// Check both named surfaces.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const override;

        /// Register the contact pair.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the fixed penalty parameters.
        ///
        /// @param[in] p_values Empty list for this load.
        /// @return TorchFEA contact parameters.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };

    /// Self-contact on a named instance surface.
    class SelfContact : public BaseFEAComponent
    {
    public:
        std::string m_instance_name;  ///< Assembly instance.
        std::string m_surface_name;   ///< Target surface.
        double m_penalty_threshold_h; ///< Contact cutoff in model units.

        /// Define a SelfContact component.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_instance_name Target assembly instance.
        /// @param[in] p_surface_name Target surface set.
        /// @param[in] p_penalty_threshold_h Interaction cutoff in model units.
        SelfContact(std::string p_name, std::string p_instance_name, std::string p_surface_name,
                    double p_penalty_threshold_h = 1.5);

        /// Check the target set on the named instance.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const override;

        /// Register the SelfContact definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;

        /// Build the step parameters for this load.
        ///
        /// @param[in] p_values Empty list for this load.
        /// @return TorchFEA SelfContact parameters.
        std::shared_ptr<const torchfea::LoadParameters> load_parameters(
            const std::vector<double> &p_values) const override;
    };
}
