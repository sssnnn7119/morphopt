#pragma once

#include "optcore/objectivevars/base.h"

#include <optional>
#include <utility>

namespace morphopt
{
    /// Component selected from the six rigid-body reference point degrees of freedom.
    struct Displacement final : ScalarVariable
    {
        std::string m_step;
        std::string m_reference_point;
        int m_component;
        double m_coefficient = 1.;      ///< Signed weight for minimization or maximization.
        std::optional<double> m_target; ///< A target changes the response into a squared error.

        Displacement(std::string p_step, std::string p_reference_point, int p_component)
            : m_step(std::move(p_step)), m_reference_point(std::move(p_reference_point)), m_component(p_component)
        {
        }

        /// Apply the signed weight and optional squared target error.
        [[nodiscard]] at::Tensor evaluate(const States &p_states, const DesignVariables &) const override;

        /// Read one rigid-body response on the active TorchFEA graph.
        ///
        /// @param[in] p_states Equilibria keyed by load case.
        /// @return Scalar translation or rotation.
        at::Tensor operator()(const States &p_states) const;
    };
}
