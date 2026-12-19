#pragma once

#include "optcore/modelparams/params.h"

#include <pybind11/pytypes.h>

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace morphopt
{
    class PythonVariables;

    /// Input contract for an inline, differentiable scalar callback.
    struct PythonVariable
    {
        std::string m_function;
        std::string m_source;
        std::vector<std::string> m_steps;
        std::vector<std::pair<std::string, std::size_t>> m_loads;
    };

    /// Component selected from the six rigid-body reference point degrees of freedom.
    struct Displacement
    {
        std::string m_step;
        std::string m_reference_point;
        int m_component;
    };

    /// Named responses combined into one scalar using addition and subtraction.
    class ObjectiveFunction
    {
    public:
        std::map<std::string, PythonVariable> m_python;
        std::map<std::string, Displacement> m_displacements;
        std::string m_expression;
        std::vector<std::string> m_steps;
        std::vector<std::string> m_loads;

        std::vector<std::pair<char, std::string>> m_terms; ///< Signed contributions in expression order.

        pybind11::object m_fe;         ///< Live controller, empty outside the worker.
        pybind11::object m_fe_results; ///< Converged results by step.
        double m_value = 0;            ///< Current objective value.
        Json m_metrics;                ///< Named scalar responses for the history row.

        /// Check the expression and collect the selected TorchFEA dependencies.
        ///
        /// @param[in] p_definition The objective_function object of the objective node.
        /// @param[in] p_params Registered model and load cases.
        ObjectiveFunction(const Json &p_definition, const Params &p_params);

        /// Differentiate the objective and project nodal sensitivities onto each control mesh.
        ///
        /// @param[in,out] p_params Model whose control gradients are updated.
        /// @param[in] p_variables Compiled user response functions.
        void sensitivity_analysis(Params &p_params, const PythonVariables &p_variables);

        /// Archive the solved model and its load cases.
        ///
        /// @param[in] p_folder Model and results directory.
        /// @param[in] p_step One-based iteration number.
        /// @param[in] p_steps Load cases in declaration order.
        void save(const std::filesystem::path &p_folder, int p_step, const std::vector<std::string> &p_steps) const;

        /// Combine scalar responses without detaching tensor gradients.
        ///
        /// @tparam Value Scalar or differentiable tensor type.
        /// @param[in] p_values Values for the current evaluation keyed by variable name.
        /// @return One scalar objective to minimize.
        template <typename Value> Value evaluate(const std::map<std::string, Value> &p_values) const
        {
            auto result = p_values.at(this->m_terms.front().second);
            if (this->m_terms.front().first == '-')
            {
                result = -result;
            }
            for (std::size_t i = 1; i < this->m_terms.size(); ++i)
            {
                const auto &[op, name] = this->m_terms[i];
                const auto &value = p_values.at(name);
                result = op == '+' ? result + value : result - value;
            }
            return result;
        }
    };
}
