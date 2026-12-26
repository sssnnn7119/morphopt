#pragma once

#include "shapeopt/barriers.h"

#include <ATen/core/Tensor.h>

#include <filesystem>
#include <vector>

namespace morphopt
{
    struct ShapeSamples;
    class BoundaryPart;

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
        virtual ~BaseConstraints();

        /// Check references to the registered geometry before optimization starts.
        virtual void validate([[maybe_unused]] const BoundaryPart &p_part) const {}

        /// Request second derivatives at the curvature quadrature points.
        ///
        /// @return True for constraints that consume curvature samples.
        [[nodiscard]] virtual bool requires_curvature() const;

        /// Bind the frozen reference geometry for one update.
        ///
        /// @param[in] p_blocks Surface stencils in declaration order.
        /// @param[in] p_part Geometry evaluated by this updater.
        virtual void initialize([[maybe_unused]] const std::vector<ShapeSamples> &p_blocks,
                                [[maybe_unused]] const BoundaryPart &p_part)
        {
        }

        /// Release derived sample buffers after accepting the step.
        virtual void clear() {}

        /// Record any reference data shared by all outer steps.
        ///
        /// @param[in] p_folder Checkpoint directory for this constraint.
        virtual void save([[maybe_unused]] const std::filesystem::path &p_folder) const {}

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
        std::string m_name; ///< Objective type with its registration index.

        /// Release an objective through its owning updater.
        virtual ~BaseObjective();

        /// Observe the current control field and its physical gradients.
        ///
        /// @param[in] p_blocks Frozen surfaces in registration order.
        virtual void initialize([[maybe_unused]] const std::vector<ShapeSamples> &p_blocks) {}

        /// Save persistent terms at a completed step.
        ///
        /// @param[in] p_folder Objective directory.
        /// @param[in] p_step Committed step number.
        virtual void save([[maybe_unused]] const std::filesystem::path &p_folder, [[maybe_unused]] int p_step) const {}

        /// Restore a previously observed design history.
        ///
        /// @param[in] p_folder Objective directory.
        /// @param[in] p_step Committed step number.
        virtual void load([[maybe_unused]] const std::filesystem::path &p_folder, [[maybe_unused]] int p_step) {}

        /// Evaluate the physical change for a projected trial.
        ///
        /// @param[in] p_values Trial fields and frozen sensitivities.
        /// @return Differentiable scalar objective.
        virtual at::Tensor operator()(const GeometryValues &p_values) const = 0;
    };
}
