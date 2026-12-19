#pragma once

#include "shapeopt/objectivefuncs/basefuncs.h"

#include <optional>

namespace morphopt
{
    /// Shared selection and barrier controls for cavity offset constraints.
    class OffsetConstraint : public BaseConstraints
    {
    public:
        int m_surface_start = 1;                       ///< First selected surface when no explicit list is provided.
        std::optional<std::vector<int>> m_surface_ids; ///< Explicit surface indices, in evaluation order.
        double m_barrier_thre_ratio;                   ///< Transition width as a fraction of the geometric limit.
        double m_barrier_ratio = 0.;       ///< Fraction of the transition width below which no penalty applies.
        int m_p = 8;                       ///< Polynomial exponent.
        double m_penalty_scale = 1e3;      ///< Global factor on the integrated penalty.
        double m_hard_violation_beta = 8.; ///< Exponential growth beyond the transition.
        double m_normal_sign = 1.;         ///< Orientation of the offset direction.

        /// Bind thickness and resolve the selected integration surfaces once per update.
        ///
        /// @param[in] p_blocks Frozen stencils in surface order.
        /// @param[in] p_part Lined geometry evaluated by the updater.
        void initialize(const std::vector<ShapeSamples> &p_blocks, const BoundaryPart &p_part) override;

    protected:
        std::vector<std::size_t> m_selected; ///< Valid indices in the current sampling blocks.
        double m_shell_thickness = 0.;       ///< Total offset supplied by the part.

        /// Name a constraint and set its relative transition width.
        ///
        /// @param[in] p_name Registered constraint label.
        /// @param[in] p_threshold Transition width divided by the geometric limit.
        OffsetConstraint(std::string p_name, double p_threshold);

        /// Integrate the polynomial barrier with the additional boost for large violations.
        ///
        /// @param[in] p_violation Signed violation per sample.
        /// @param[in] p_threshold Width of the transition.
        /// @param[in] p_weights Sample area or pair weights.
        /// @param[in] p_tolerance Transition relaxation.
        /// @param[in] p_probe Use the calibration slope.
        /// @param[in] p_measure Record peak violations.
        /// @return Differentiable scalar penalty.
        at::Tensor integrate(const at::Tensor &p_violation, double p_threshold, const at::Tensor &p_weights,
                             double p_tolerance, bool p_probe, bool p_measure);
    };

    /// Limit inward principal curvature so the liner fits inside the local radius.
    class InwardCurvatureRadius : public OffsetConstraint
    {
    public:
        double m_margin = .4;        ///< Absolute radius allowance.
        double m_margin_ratio = .45; ///< Additional allowance as a fraction of thickness.

        /// Initialize the default curvature transition.
        InwardCurvatureRadius();

        /// Request second derivatives for the two fundamental forms.
        ///
        /// @return Always true.
        [[nodiscard]] bool requires_curvature() const override { return true; }

        /// Integrate inward curvature excess on the selected surfaces.
        ///
        /// @param[in] p_values Trial geometry and frozen quadrature.
        /// @param[in] p_tolerance Transition relaxation.
        /// @param[in] p_probe Use the calibration slope.
        /// @param[in] p_measure Record peak violations.
        /// @return Differentiable scalar penalty.
        at::Tensor operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe,
                              bool p_measure) override;
    };

    /// Penalize mutually facing offset surfaces that approach too closely.
    class OffsetSurfaceMinThickness : public OffsetConstraint
    {
    public:
        std::optional<double> m_min_distance; ///< Required clearance, defaulting to twice the shell thickness.
        double m_search_ratio = 1.5;          ///< Search radius divided by minimum clearance.
        double m_normal_opposition_thre = 0.; ///< Initial cutoff on opposing unit normals.
        double m_normal_min = -.7;            ///< Normal dot product for full activation.
        double m_normal_max = -.5;            ///< Normal dot product for zero activation.

        /// Initialize the default thickness transition.
        OffsetSurfaceMinThickness();

        /// Freeze nearby pairs and their normal-dependent clearance targets.
        ///
        /// @param[in] p_blocks Frozen stencils in surface order.
        /// @param[in] p_part Lined geometry evaluated by the updater.
        void initialize(const std::vector<ShapeSamples> &p_blocks, const BoundaryPart &p_part) override;

        /// Release candidate pairs after accepting the update.
        void clear() override { this->m_pairs.clear(); }

        /// Integrate the clearance violation on opposing pairs.
        ///
        /// @param[in] p_values Trial geometry and frozen quadrature.
        /// @param[in] p_tolerance Transition relaxation.
        /// @param[in] p_probe Use the calibration slope.
        /// @param[in] p_measure Record peak violations.
        /// @return Differentiable scalar penalty.
        at::Tensor operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe,
                              bool p_measure) override;

    private:
        /// Frozen neighbor rows on one cavity.
        struct Pairs
        {
            std::size_t m_surface;        ///< Sample block index.
            at::Tensor m_first, m_second; ///< Endpoints in the sample block.
            at::Tensor m_required;        ///< Target distance for each pair.
        };
        std::vector<Pairs> m_pairs; ///< Selected cavities with active neighbors.
        double m_distance = 0.;     ///< Resolved minimum clearance.
    };
}
