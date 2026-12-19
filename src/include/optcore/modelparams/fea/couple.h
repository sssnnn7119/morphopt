#pragma once

#include "optcore/modelparams/fea/base_component.h"
#include "optcore/modelparams/geometry.h"

#include <string>

namespace morphopt
{
    /// Kinematic coupling of an instance node set to a reference point.
    class Couple : public BaseFEAComponent
    {
    public:
        std::string m_instance_name;  ///< Assembly instance.
        std::string m_set_nodes_name; ///< Target node set.
        std::string m_rp_name;        ///< Coupled reference point.

        /// Read the Couple definition.
        ///
        /// @param[in] p_node Named FEA component node.
        /// @param[in] p_geometry Assembly used to resolve the target region.
        Couple(const Json &p_node, const GeometryParams &p_geometry);

        /// Register the Couple definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;
    };
}
