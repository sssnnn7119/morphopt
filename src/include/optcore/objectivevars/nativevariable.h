#pragma once

#include "optcore/objectivevars/base.h"

#include <utility>

namespace morphopt
{
    /// Native differentiable expression over the equilibria and design variables.
    struct NativeVariable final : ScalarVariable
    {
        explicit NativeVariable(Scalar p_function) : m_function(std::move(p_function)) {}

        [[nodiscard]] at::Tensor evaluate(const States &p_states, const DesignVariables &p_design) const override
        {
            return m_function(p_states, p_design);
        }

    private:
        Scalar m_function;
    };
}
