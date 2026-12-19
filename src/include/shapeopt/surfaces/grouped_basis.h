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

        /// Bind a uniform-width tensor-product stencil.
        ///
        /// @param[in] p_ids Control indices by support and query.
        /// @param[in] p_weights Coefficients by component, support and query.
        GroupedBasis(Tensor p_ids, Tensor p_weights);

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
        std::shared_ptr<const BspSurface> m_bsp; ///< Periodic projection rules, for B-spline samples.
        bool m_follower = false;                 ///< Projected by a rigid transform of another active block.
        bool m_active = false;                   ///< Include the surface in the current shape update.
        Tensor m_faces;                          ///< Oriented integration triangles in sampling order.
        Tensor m_origin, m_gradient, m_primary, m_linear, m_translation, m_area, m_quadrature;
        std::optional<GroupedBasis> m_basis, m_derivatives;

        Tensor m_fixed_normals; ///< Inward normals of a fixed triangulation.

        /// Evaluate the reference points used for local integration and pair searches.
        ///
        /// @return Frozen sample positions in the surface's integration order.
        [[nodiscard]] Tensor reference_positions() const
        {
            return m_basis ? (*m_basis)(m_origin).select(1, 2) : m_origin;
        }

        /// Evaluate a surface and its consistently oriented normal.
        ///
        /// @param[in] p_controls Projected control or vertex positions.
        /// @param[in] p_cavity Invert the direction for an interior boundary.
        /// @return Sample coordinates and unit normals.
        [[nodiscard]] std::pair<Tensor, Tensor> geometry(const Tensor &p_controls, bool p_cavity) const;

        /// Apply the primary-to-image correspondence and fixed cap coordinates.
        ///
        /// @param[in] p_points Trial control positions.
        /// @return Symmetric controls in the original index order.
        Tensor project(const Tensor &p_points) const;

        /// Construct an empty set of fields for an explicitly supplied quadrature.
        ShapeSamples() = default;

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
