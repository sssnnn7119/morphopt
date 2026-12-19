#pragma once

#include "shapeopt/barriers.h"

#include <ATen/core/Tensor.h>

#include <vector>

namespace morphopt
{
    struct ShapeSamples;

    /// Borrowed surface fields for a single trial, ordered by surface registration.
    struct GeometryValues
    {
        const std::vector<ShapeSamples> &m_blocks; ///< Frozen quadrature and shape sensitivities.
        const std::vector<at::Tensor> &m_controls; ///< Projected control coordinates.
        std::vector<at::Tensor> m_positions;       ///< Evaluated surface points.
        std::vector<at::Tensor> m_normals;         ///< Corresponding oriented unit normals.
    };

    /// A geometric constraint in the shape subproblem.
    class BaseConstraints
    {
    public:
        Barrier m_barrier; ///< Per-constraint transition, surcharge and peak.

        /// Release a constraint through its owning updater.
        virtual ~BaseConstraints() = default;

        /// Evaluate the unweighted integral at a trial design.
        ///
        /// @param[in] p_values Trial fields and frozen quadrature.
        /// @param[in] p_tolerance Current transition relaxation.
        /// @param[in] p_probe Enable the calibration slope.
        /// @param[in] p_measure Collect peak violations.
        /// @return Differentiable scalar penalty.
        virtual at::Tensor operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe,
                                      bool p_measure) = 0;
    };

    /// A local objective in the shape subproblem.
    class BaseObjective
    {
    public:
        /// Release an objective through its owning updater.
        virtual ~BaseObjective() = default;

        /// Evaluate the physical change for a projected trial.
        ///
        /// @param[in] p_values Trial fields and frozen sensitivities.
        /// @return Differentiable scalar objective.
        virtual at::Tensor operator()(const GeometryValues &p_values) const = 0;
    };
}
