#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <cstdint>

#include <assembly/loads/spring_rp_point.h>
#include <assembly/loads/spring_rp_rp.h>
#include <assembly/loads/penalty_dof.h>

namespace morphopt
{
    /// Axial spring between a reference point and a fixed anchor.
    class SpringToGround : public FEAComponent<torchfea::SpringRpPointDefinition>
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name Target reference point.
        SpringToGround(std::string p_name, std::string p_rp_name);
    };

    /// Axial spring between two reference points.
    class SpringBetweenRPs : public FEAComponent<torchfea::SpringRpRpDefinition>
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name1 First reference point.
        /// @param[in] p_rp_name2 Second reference point.
        SpringBetweenRPs(std::string p_name, std::string p_rp_name1, std::string p_rp_name2);
    };

    /// Penalty on a local generalized coordinate.
    class PenaltyDoF : public FEAComponent<torchfea::PenaltyDofDefinition>
    {
    public:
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
    };
}
