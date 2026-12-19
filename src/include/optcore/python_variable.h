#pragma once

#include <pybind11/pybind11.h>

#include "optcore/objfunc.h"

namespace morphopt
{
    /// Python hooks owned by one task, valid only while its interpreter is alive.
    class PythonVariables
    {
    public:
        /// Check the syntax and entry points without running module statements.
        ///
        /// @param[in] p_objective Objective containing the inline definitions.
        static void check(const ObjectiveFunction &p_objective);

        /// Load trusted variable functions once in an active Python interpreter.
        ///
        /// @param[in] p_objective Objective that outlives the callbacks.
        explicit PythonVariables(const ObjectiveFunction &p_objective);

        /// Evaluate scalar variables against live TorchFEA states in the adjoint callback.
        ///
        /// @param[in] p_states Borrowed per-step states for this evaluation.
        /// @param[out] p_metrics Optional scalar observations for the history row.
        /// @return Differentiable scalar tensor from the common C++ expression.
        pybind11::object evaluate(const pybind11::dict &p_states, Json *p_metrics = nullptr) const;

    private:
        const ObjectiveFunction &m_objective;
        std::map<std::string, pybind11::object> m_functions;
    };
}
