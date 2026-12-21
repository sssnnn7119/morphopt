#pragma once

#include "optcore/modelparams/params.h"
#include "optcore/python_variable.h"
#include "utils/json.h"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace morphopt
{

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

        /// Read one rigid-body response on the active TorchFEA graph.
        ///
        /// @param[in] p_states Equilibria keyed by load case.
        /// @return Scalar translation or rotation.
        at::Tensor operator()(const std::map<std::string, torchfea::api::StaticSensitivityState> &p_states) const;
    };

    /// Scalar objective evaluated on differentiable design and equilibrium states.
    class ObjectiveFunction
    {
    public:
        using States = std::map<std::string, torchfea::api::StaticSensitivityState>;

        /// A native callback may return just its scalar or also report signed contributions.
        struct Result
        {
            at::Tensor m_value;                  ///< Differentiable scalar passed to the adjoint.
            std::vector<double> m_contributions; ///< Optional history values in expression order.
            std::vector<std::pair<std::string, double>> m_measurements; ///< Observations outside the loss.

            /// Accept a plain tensor from a user-defined objective.
            ///
            /// @param[in] p_value Scalar tensor with its computation graph intact.
            /// @param[in] p_contributions Optional signed terms for the history row.
            Result(at::Tensor p_value, std::vector<double> p_contributions = {})
                : m_value(std::move(p_value)), m_contributions(std::move(p_contributions))
            {
            }
        };

        using Function = std::function<Result(const States &, const DesignVariables &)>;

        std::map<std::string, PythonVariable> m_python;      ///< Inline functions for the external adjoint.
        std::map<std::string, Displacement> m_displacements; ///< Built-in responses sent to the Python process.
        std::vector<std::string> m_metric_names;             ///< Observations returned by Python, in declaration order.
        std::string m_expression;
        std::vector<std::string> m_steps;
        std::vector<std::string> m_loads; ///< Whole Jacobian blocks requested by native objectives.

        std::vector<std::pair<char, std::string>> m_terms; ///< Signed terms sent to the Python process.

        std::optional<torchfea::api::FEAController> m_fe; ///< Live controller, empty before the first solve.
        double m_value = 0;                               ///< Current objective value.
        Json m_metrics;                                   ///< Named scalar responses for the history row.

        /// Define a differentiable C++ scalar directly on the selected equilibria.
        ///
        /// @param[in] p_steps Required load cases.
        /// @param[in] p_function Callback returning one floating scalar tensor.
        /// @param[in] p_loads Optional load Jacobians to compute for each step.
        ObjectiveFunction(std::vector<std::string> p_steps, Function p_function, std::vector<std::string> p_loads = {});

        /// Define an expression that needs the external Python adjoint.
        ///
        /// @param[in] p_steps Required load cases.
        /// @param[in] p_python Inline variables evaluated by the interpreter.
        /// @param[in] p_displacements Built-in variables evaluated alongside the Python functions.
        /// @param[in] p_terms Ordered signs and names from the expression.
        ObjectiveFunction(std::vector<std::string> p_steps, std::map<std::string, PythonVariable> p_python,
                          std::map<std::string, Displacement> p_displacements,
                          std::vector<std::pair<char, std::string>> p_terms);

        /// Check objective dependencies against registered model components.
        ///
        /// @param[in] p_fea Complete FEA model and load cases.
        void validate(const FEAParams &p_fea) const;

        /// Differentiate a solved model with respect to a named, possibly coupled design.
        /// @param[in] p_definition Solved finite element model.
        /// @param[in] p_results Converged load cases.
        /// @param[in] p_design Independent coordinates at equilibrium.
        /// @param[in] p_apply Differentiable mapping from the coordinates to model parameters.
        /// @param[in] p_folder Archive shared with the optional Python process.
        /// @param[in] p_step One-based archive index.
        /// @return Total derivatives in the original component order and shapes.
        DesignVariables design_gradient(const torchfea::api::AssemblyDefinitionView &p_definition,
                                        const std::vector<torchfea::api::StaticResult> &p_results,
                                        const DesignVariables &p_design, const ApplyDesign &p_apply,
                                        const std::filesystem::path &p_folder, int p_step);

        /// Collect the design, compute its gradients and record the scalar responses.
        /// @param[in] p_params Model components and their parameterizations.
        /// @param[in] p_folder Saved finite element model and equilibria.
        /// @param[in] p_step Current step in the archive.
        /// @return Physical gradient by collection and component.
        DesignVariables sensitivity_analysis(const Params &p_params, const std::filesystem::path &p_folder, int p_step);

        /// Archive the solved model and its load cases.
        ///
        /// @param[in] p_folder Model and results directory.
        /// @param[in] p_step One-based iteration number.
        /// @param[in] p_steps Load cases in declaration order.
        void save(const std::filesystem::path &p_folder, int p_step, const std::vector<std::string> &p_steps);

    private:
        Function m_function; ///< Required for every native objective, including parsed expressions.
        std::unique_ptr<PythonVariables> m_python_worker; ///< Created only for the first mixed sensitivity.
    };
}
