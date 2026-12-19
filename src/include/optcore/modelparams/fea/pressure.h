#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <string>

#include <assembly/loads/pressure.h>

namespace morphopt
{
    /// Pressure on a named instance surface.
    class Pressure : public FEAComponent<torchfea::PressureDefinition>
    {
    public:
        /// Define a Pressure component.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_instance_name Target assembly instance.
        /// @param[in] p_surface_name Target surface set.
        Pressure(std::string p_name, std::string p_instance_name, std::string p_surface_name);

        /// Check the target set on the named instance.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const override;
    };
}
