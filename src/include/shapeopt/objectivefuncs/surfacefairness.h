#pragma once

#include "optcore/validation.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// Bound surface curvature during a shape update.
    struct Fairness : BaseConstraints
    {
        double m_max_curvature; ///< Maximum squared curvature in inverse squared model lengths.

        /// Set the upper curvature bound.
        ///
        /// @param[in] p_max_curvature Positive curvature limit.
        explicit Fairness(double p_max_curvature) : m_max_curvature(p_max_curvature)
        {
            detail::require(p_max_curvature > 0, "Invalid max_curvature");
            m_barrier.m_name = "Fairness";
        }

        /// Request second derivatives for the two fundamental forms.
        ///
        /// @return Always true.
        [[nodiscard]] bool requires_curvature() const override { return true; }

        /// Freeze compensation for the initial B-spline parameterization.
        ///
        /// @param[in] p_blocks Derivative stencils in surface order.
        /// @param[in] p_part Boundary part owning the sample sets.
        void initialize(const std::vector<ShapeSamples> &p_blocks, const BoundaryPart &p_part) override;

        /// Save initial B-spline factors once for all steps.
        ///
        /// @param[in] p_folder Checkpoint directory for this constraint.
        void save(const std::filesystem::path &p_folder) const override;

        /// Evaluate the Fairness penalty in surface order.
        ///
        /// @param[in] p_values Current differentiable surface fields.
        /// @param[in] p_tolerance Transition relaxation.
        /// @param[in] p_probe Enable the calibration slope.
        /// @param[in] p_measure Collect peak violations.
        /// @return Unweighted integral.
        at::Tensor operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe,
                              bool p_measure) override;

    private:
        std::vector<at::Tensor> m_compensation; ///< Reference metric factors by surface index.
    };
}
