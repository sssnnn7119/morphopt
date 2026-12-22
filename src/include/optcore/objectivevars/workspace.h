#pragma once

#include "optcore/objectivevars/base.h"

#include <array>
#include <vector>

namespace morphopt
{
    /// Boundary integral of the task-space image of a two- or three-input actuation box.
    class Workspace final : public ScalarVariable
    {
    public:
        /// Reference point coordinates included in the integral.
        enum class Kind
        {
            Plane,
            Space,
            Rotation,
            Pose
        };

        /// One actuation coordinate can drive several load parameters together.
        struct Input
        {
            double m_upper; ///< Upper limit of an input ranging from zero to this value.
            std::vector<std::pair<std::string, int64_t>> m_parameters; ///< Load names and parameter columns.
        };

        /// One oriented Gauss point in the same order as the UI-generated load cases.
        struct Sample
        {
            std::array<double, 3> m_point{}; ///< Input coordinates, with the last one unused in 2D.
            double m_weight;                 ///< Gauss weight including orientation and actuation-domain scaling.
            int m_first;                     ///< First tangent input.
            int m_second;                    ///< Second tangent input, or -1 on an edge.
        };

        /// Prepare the workspace objective and its boundary quadrature.
        ///
        /// @param[in] p_kind Selected translation, rotation or planar pose coordinates.
        /// @param[in] p_reference_point Reference point defining the output motion.
        /// @param[in] p_inputs Ordered independent actuation groups.
        /// @param[in] p_steps Load cases in Gauss point order.
        /// @param[in] p_order Number of Gauss points along each free input.
        Workspace(Kind p_kind, std::string p_reference_point, std::vector<Input> p_inputs,
                  std::vector<std::string> p_steps, int p_order);

        double m_coefficient = 1.;   ///< Signed weight for the expression.
        double m_normalization = 1.; ///< Positive scale of the workspace measure.

        /// Apply the signed weight and normalization to the integrated measure.
        [[nodiscard]] at::Tensor evaluate(const States &p_states, const DesignVariables &) const override;

        /// Read the load coordinates and signed integration weights.
        ///
        /// @return Edge or face samples in task order.
        [[nodiscard]] const auto &samples() const { return this->m_samples; }

        /// Integrate a differentiable response on the prepared boundary.
        ///
        /// @param[in] p_motion Sample-by-component response values.
        /// @param[in] p_jacobian Sample-by-component-by-input derivatives.
        /// @return Unsigned workspace measure before objective scaling.
        [[nodiscard]] at::Tensor measure(const at::Tensor &p_motion, const at::Tensor &p_jacobian) const;

        /// Gather the selected motion and grouped load derivatives from the solved system.
        ///
        /// @param[in] p_states Differentiable TorchFEA states by load case.
        /// @return Unsigned workspace measure on the adjoint graph.
        [[nodiscard]] at::Tensor operator()(const States &p_states) const;

    private:
        Kind m_kind;
        std::string m_reference_point;
        std::vector<Input> m_inputs;
        std::vector<std::string> m_steps;
        std::vector<Sample> m_samples;
    };
}
