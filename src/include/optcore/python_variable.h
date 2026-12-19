#pragma once
#include "optcore/objfunc.h"

namespace morphopt
{
    /// Optional external evaluator for tasks with Python variables.
    struct PythonVariables
    {
        /// Parse callbacks without evaluating their module bodies.
        /// @param[in] p_objective Validated task objective.
        static void check(const ObjectiveFunction &p_objective);

        /// Compute one mixed objective and its adjoint using saved equilibria.
        /// @param[in] p_objective Validated task objective.
        /// @param[in] p_folder Model and solution archive.
        /// @param[in] p_step Archived step index.
        /// @param[in] p_part Name of the design part.
        /// @param[out] p_values Unweighted scalar responses.
        /// @return CPU derivative by volume node.
        static at::Tensor evaluate(const ObjectiveFunction &p_objective, const std::filesystem::path &p_folder,
                                   int p_step, const std::string &p_part, std::map<std::string, double> &p_values);
    };
}
