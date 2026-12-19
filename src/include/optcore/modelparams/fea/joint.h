#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <assembly/loads/spherical_joint.h>
#include <assembly/loads/single_dof_joint.h>

namespace morphopt
{
    /// Spherical joint at a common connection point.
    class SphericalJoint : public FEAComponent<torchfea::SphericalJointDefinition>
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name1 First reference point.
        /// @param[in] p_rp_name2 Second reference point.
        SphericalJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2);
    };

    /// Joint with one permitted direction of relative motion.
    class SingleDoFJoint : public FEAComponent<torchfea::SingleDoFJointDefinition>
    {
    public:
        /// Define the load and its target.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name1 First reference point.
        /// @param[in] p_rp_name2 Second reference point.
        SingleDoFJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2);
    };
}
