#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <assembly/loads/body_force.h>

namespace morphopt
{
    /// Body force density applied to an element block.
    class BodyForce : public FEAComponent<torchfea::BodyForceDefinition>
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_instance_name Assembly instance.
        /// @param[in] p_element_name Target element block.
        BodyForce(std::string p_name, std::string p_instance_name, std::string p_element_name);

        /// Resolve the instance before constructing the assembly.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const override;
    };
}
