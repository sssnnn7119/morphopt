#pragma once

#include "optcore/modelparams/fea/base_component.h"

namespace morphopt
{
    /// Cartesian force applied to a reference point.
    class ConcentratedForce : public FEAComponent<torchfea::api::LoadDefinition>
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name Target reference point.
        ConcentratedForce(std::string p_name, std::string p_rp_name);
    };

    /// Cartesian moment applied to a reference point.
    class ConcentratedMoment : public FEAComponent<torchfea::api::LoadDefinition>
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name Target reference point.
        ConcentratedMoment(std::string p_name, std::string p_rp_name);
    };
}
