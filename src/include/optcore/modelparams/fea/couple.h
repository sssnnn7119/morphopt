#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <string>

#include <assembly/constraints/couple.h>

namespace morphopt
{
    /// Kinematic coupling of an instance node set to a reference point.
    class Couple : public FEAComponent<torchfea::CoupleDefinition>
    {
    public:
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
    };
}
