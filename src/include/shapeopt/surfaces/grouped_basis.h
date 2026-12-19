#pragma once

#include "shapeopt/surfaces/control_mesh.h"

#include <ATen/ATen.h>

namespace morphopt
{
    using at::Tensor;

    /// Fixed sparse stencils grouped by support size for differentiable batched products.
    class GroupedBasis
    {
    public:
        /// Bind positions and first derivatives or first and second derivatives.
        ///
        /// @param[in] p_basis CPGEO basis table.
        /// @param[in] p_second Select the five curvature derivatives.
        /// @param[in] p_device Evaluation device.
        GroupedBasis(const cpgeo_basis_value &p_basis, bool p_second, const at::Device &p_device);

        /// Gather controls once per group and restore query order.
        ///
        /// Backward applies the fixed transpose, summing repeated control indices.
        /// First-order curvature stencils omit samples whose entire gradient is zero.
        ///
        /// @param[in] p_controls Differentiable control coordinates.
        /// @return Tensor with shape (query, component, xyz).
        Tensor operator()(const Tensor &p_controls) const;

    private:
        std::vector<std::pair<Tensor, Tensor>> m_groups;
        Tensor m_order;
    };

    /// Frozen surface integration and symmetry data for one subproblem.
    struct ShapeSamples
    {
        Tensor m_origin, m_gradient, m_primary, m_mask, m_translation, m_area, m_quadrature;
        std::optional<GroupedBasis> m_basis, m_derivatives;

        /// Apply the primary-to-image correspondence and fixed cap coordinates.
        ///
        /// @param[in] p_points Trial control positions.
        /// @return Symmetric controls in the original index order.
        Tensor project(const Tensor &p_points) const;

        /// Bind symmetry, refined triangle samples and the three-point curvature rule.
        ///
        /// @param[in] p_mesh Current CPGEO state.
        /// @param[in] p_gradient Derivative by control point.
        /// @param[in] p_device Device for differentiation.
        /// @param[in] p_active Whether controls can move.
        /// @param[in] p_fairness Whether to prepare curvature samples.
        ShapeSamples(const ControlMesh &p_mesh, const Tensor &p_gradient, const at::Device &p_device, bool p_active,
                     bool p_fairness);
    };
}
