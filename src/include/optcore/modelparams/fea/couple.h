#pragma once

#include "optcore/modelparams/fea/base_component.h"
#include "optcore/modelparams/geometry.h"

#include <string>

namespace morphopt
{
    /// Kinematic coupling of an instance node set to a reference point.
    class Couple : public ReferencePointComponent
    {
    public:
        std::string m_instance_name;  ///< Assembly instance.
        std::string m_set_nodes_name; ///< Target node set.

        /// Define a Couple component.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_instance_name Target assembly instance.
        /// @param[in] p_set_nodes_name Target node set.
        /// @param[in] p_rp_name Coupled reference point.
        Couple(std::string p_name, std::string p_instance_name, std::string p_set_nodes_name, std::string p_rp_name);

        /// Check the target set on the named instance.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const override;

        /// Register the Couple definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;
    };
}
