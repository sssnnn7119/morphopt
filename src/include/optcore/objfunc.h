#pragma once

#include "optcore/expression.h"
#include "optcore/objectivevars/base.h"
#include "optcore/objectivevars/pythonvariable.h"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace morphopt
{
    /// Scalar objective evaluated on differentiable design and equilibrium states.
    class ObjectiveFunction
    {
    public:
        using States = ObjectiveVariable::States;
        using Variables = std::map<std::string, std::unique_ptr<ObjectiveVariable>>;
        using Observations = std::vector<std::pair<std::string, std::unique_ptr<ObjectiveVariable>>>;

        using Result = Expression::Result;
        using Function = Expression::Function;

        Variables m_variables; ///< Scalars available to the expression, keyed by identifier.
        Expression m_expression;
        Observations m_observations; ///< History only.
        std::vector<std::string> m_steps;
        std::vector<std::string> m_loads; ///< Whole Jacobian blocks requested by native objectives.

        std::optional<torchfea::api::FEAController> m_fe; ///< Live controller, empty before the first solve.
        double m_value = 0;                               ///< Current objective value.
        Json m_metrics;                                   ///< Named scalar responses for the history row.

        /// Define a differentiable C++ scalar directly on the selected equilibria.
        ///
        /// @param[in] p_steps Required load cases.
        /// @param[in] p_function Callback returning one floating scalar tensor.
        /// @param[in] p_loads Optional load Jacobians to compute for each step.
        ObjectiveFunction(std::vector<std::string> p_steps, Function p_function, std::vector<std::string> p_loads = {});

        /// Compile an expression against its named variables.
        /// @param[in] p_steps Required load cases in solver order.
        /// @param[in] p_variables Scalar definitions owned by the objective.
        /// @param[in] p_expression Arithmetic expression referencing the declared names.
        ObjectiveFunction(std::vector<std::string> p_steps, Variables p_variables, std::string p_expression);

        /// Compile external callbacks without executing user code or starting a solve.
        void check_callbacks();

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
        /// Bind each variable once, including scalars referenced repeatedly by the expression.
        [[nodiscard]] ObjectiveVariable::Bindings bind_variables();

        /// Report observations first, followed by each expression operand in order.
        void record(const Result &p_result);

        std::unique_ptr<PythonVariable::Session> m_python;
    };
}
