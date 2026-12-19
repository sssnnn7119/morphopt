#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <string>

#include <assembly/loads/contact.h>
#include <assembly/loads/contact_self.h>

namespace morphopt
{
    /// Repulsive contact between two named surfaces.
    class Contact : public FEAComponent<torchfea::ContactDefinition>
    {
    public:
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
    };

    /// Self-contact on a named instance surface.
    class SelfContact : public FEAComponent<torchfea::ContactSelfDefinition>
    {
    public:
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
    };
}
