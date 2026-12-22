#pragma once

#include "optcore/objectivevars/base.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace morphopt
{
    /// Compile named scalar responses into a TorchFEA objective callback.
    struct Expression
    {
        using States = ObjectiveVariable::States;

        /// A native callback may also report individual history values alongside its scalar.
        struct Result
        {
            at::Tensor m_value;                  ///< Differentiable scalar passed to the adjoint.
            std::vector<double> m_contributions; ///< Optional history values in reporting order.
            std::vector<std::pair<std::string, double>> m_measurements; ///< Observations outside the loss.

            Result() = default;

            /// Accept a plain tensor from a user-defined objective.
            ///
            /// @param[in] p_value Scalar tensor with its computation graph intact.
            /// @param[in] p_contributions Optional values for the history row.
            Result(at::Tensor p_value, std::vector<double> p_contributions = {})
                : m_value(std::move(p_value)), m_contributions(std::move(p_contributions))
            {
            }
        };

        using Function = std::function<Result(const States &, const DesignVariables &)>;

        using Values = std::map<std::string, at::Tensor>;
        using Batch = std::function<Values(const States &, const DesignVariables &)>;

        std::string m_text; ///< Original spelling for task inspection.
        /// Variable names in expression order, including repeated references for history.
        std::vector<std::string> m_references;

        Expression() = default;

        /// Wrap a hand-written objective with the same observation handling as a parsed expression.
        explicit Expression(Function p_function);

        /// Parse arithmetic, checking every declared variable against its uses.
        /// @param[in] p_text Objective expression from the task.
        /// @param[in] p_names Variables supplied by the objective components.
        /// @throws std::invalid_argument On malformed syntax, duplicate, unknown or unused variables.
        Expression(std::string_view p_text, const std::vector<std::string> &p_names);

        /// Bind all responses to the same signature as a hand-written C++ objective.
        /// @param[in] p_scalars Scalar callbacks evaluated once per name on each invocation.
        /// @param[in] p_observations History labels in declaration order, stored under "#<label>".
        /// @param[in] p_batch Optional group of named scalars evaluated together.
        /// @return A callable owning the compiled expression and the response callbacks.
        [[nodiscard]] Function bind(ObjectiveVariable::Scalars p_scalars, std::vector<std::string> p_observations = {},
                                    Batch p_batch = {}) const;

    private:
        /// Per-design bindings share the state of a hand-written callback.
        std::shared_ptr<const Function> m_function;

        /// Evaluate the compiled expression on the native adjoint graph.
        /// @param[in] p_values Differentiable scalars keyed by variable name.
        /// @return Scalar tensor retaining the derivatives of all referenced variables.
        [[nodiscard]] at::Tensor evaluate(const Values &p_values) const;

        /// Postfix operands and operators. A trailing "()" distinguishes a call from a variable.
        std::vector<std::variant<double, std::string>> m_program;
    };
}
