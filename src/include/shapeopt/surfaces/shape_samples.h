#pragma once

#include "shapeopt/surfaces/base_surface.h"

#include <ATen/ATen.h>

#include <memory>
#include <tuple>

namespace morphopt
{
    using at::Tensor;

    class BspSurface;

    /// Frozen surface integration and symmetry data for one subproblem.
    struct ShapeSamples
    {
        std::shared_ptr<const BspSurface> m_bsp; ///< Periodic projection rules, for B-spline samples.
        bool m_follower = false;                 ///< Projected by a rigid transform of another active block.
        bool m_active = false;                   ///< Include the surface in the current shape update.
        Tensor m_faces;                          ///< Oriented integration triangles in sampling order.
        Tensor m_origin, m_gradient, m_primary, m_linear, m_translation, m_area, m_quadrature;
        ControlPointSurface::BasisMap m_basis;       ///< Positions and tangents at the integration sites.
        ControlPointSurface::BasisMap m_derivatives; ///< Five curvature derivatives when requested.

        Tensor m_fixed_normals; ///< Inward normals of a fixed triangulation.

        /// Evaluate the reference points used for local integration and pair searches.
        ///
        /// @return Frozen sample positions in the surface's integration order.
        [[nodiscard]] Tensor reference_positions() const { return m_basis ? m_basis(m_origin).select(1, 0) : m_origin; }

        /// Evaluate a surface and its consistently oriented normal.
        ///
        /// @param[in] p_controls Projected control or vertex positions.
        /// @param[in] p_cavity Invert the direction for an interior boundary.
        /// @return Sample coordinates and unit normals.
        [[nodiscard]] std::tuple<Tensor, Tensor> geometry(const Tensor &p_controls, bool p_cavity) const;

        /// Apply the primary-to-image correspondence and fixed cap coordinates.
        ///
        /// @param[in] p_points Trial control positions.
        /// @return Symmetric controls in the original index order.
        Tensor project(const Tensor &p_points) const;

        /// Construct an empty set of fields for an explicitly supplied quadrature.
        ShapeSamples() = default;

        /// Bind symmetry, refined triangle samples and the three-point curvature rule.
        ///
        /// @param[in] p_surface Registered surface at the current equilibrium.
        /// @param[in] p_gradient Derivative by control point.
        /// @param[in] p_device Device for differentiation.
        /// @param[in] p_fairness Whether to prepare curvature samples.
        ShapeSamples(const std::shared_ptr<BaseSurface> &p_surface, const Tensor &p_gradient,
                     const at::Device &p_device, bool p_fairness);
    };
}
