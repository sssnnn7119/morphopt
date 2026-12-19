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

        /// Define a BoundaryCondition component.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_instance_name Target assembly instance.
        /// @param[in] p_set_nodes_name Target node set.
        /// @param[in] p_index_dof Constrained XYZ indices.
        BoundaryCondition(std::string p_name, std::string p_instance_name, std::string p_set_nodes_name,
                          std::vector<int64_t> p_index_dof);

        /// Check the target set on the named instance.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        void validate(const GeometryParams &p_geometry) const override;

        /// Register the BoundaryCondition definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;
    };
}
