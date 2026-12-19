#pragma once

#include "optcore/modelparams/fea/base_component.h"
#include "optcore/modelparams/geometry.h"

#include <string>
#include <vector>

namespace morphopt
{
    /// Constrained translational components of a node set.
    class BoundaryCondition : public BaseFEAComponent
    {
    public:
        std::string m_instance_name;      ///< Assembly instance.
        std::string m_set_nodes_name;     ///< Target node set.
        std::vector<int64_t> m_index_dof; ///< Translation indices in XYZ order.

        /// Read the BoundaryCondition definition.
        ///
        /// @param[in] p_node Named FEA component node.
        /// @param[in] p_geometry Assembly used to resolve the target region.
        BoundaryCondition(const Json &p_node, const GeometryParams &p_geometry);

        /// Register the BoundaryCondition definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;
    };
}
