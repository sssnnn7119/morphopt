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
                          std::vector<int64_t> p_index_dof = {0, 1, 2});

        /// Check the target set on the named instance.
        ///
        /// @param[in] p_geometry Complete assembly geometry.
        /// @param[in] p_fea Registered FEA components and steps.
        void validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const override;

        /// Register the BoundaryCondition definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;
    };

    /// Constrain selected translation or rotation components of a reference point.
    class ReferencePointBoundaryCondition : public ReferencePointComponent
    {
    public:
        std::vector<int64_t> m_index_dof; ///< Translations 0-2 and rotations 3-5.

        /// Define a reference point support.
        ///
        /// @param[in] p_name Registered component name.
        /// @param[in] p_rp_name Target reference point.
        /// @param[in] p_index_dof Constrained component indices.
        ReferencePointBoundaryCondition(std::string p_name, std::string p_rp_name,
                                        std::vector<int64_t> p_index_dof = {0, 1, 2});

        /// Register the reference point support.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;
    };
}
