#pragma once

#include "optcore/modelparams/params.h"
#include "utils/json.h"

#include <ATen/core/Tensor.h>
#include <filesystem>
#include <map>

namespace morphopt
{
    class ObjectiveFunction;

    /// One private interpreter and synchronous exchange directory per mixed objective.
    class PythonVariables
    {
    public:
        /// Scalar responses and total derivative from one mixed objective evaluation.
        struct Result
        {
            std::map<std::string, double> m_values; ///< Unweighted responses by variable name.
            at::Tensor m_gradient;                  ///< Total CPU derivative in flattened design order.
        };

        /// Reserve an exchange directory before starting the interpreter.
        PythonVariables();

        /// Shut down the interpreter and remove its files.
        ~PythonVariables();
        PythonVariables(const PythonVariables &) = delete;
        PythonVariables &operator=(const PythonVariables &) = delete;

        /// Parse callbacks without evaluating their module bodies.
        /// @param[in] p_objective Validated task objective.
        static void check(const ObjectiveFunction &p_objective);

        /// Compute one mixed objective and its adjoint using saved equilibria.
        /// @param[in] p_objective Validated task objective.
        /// @param[in] p_folder Model and solution archive.
        /// @param[in] p_step Archived step index.
        /// @param[in] p_model Definition with differentiable assembly fields.
        /// @param[in] p_results Solved equilibria with the actual load parameter widths for each step.
        /// @param[in] p_design Named views on the shared design leaf.
        /// @param[in] p_leaf Independent flattened coordinates.
        /// @return Named scalar responses and the total derivative in design order.
        [[nodiscard]] Result evaluate(const ObjectiveFunction &p_objective, const std::filesystem::path &p_folder,
                                      int p_step, const torchfea::api::AssemblyDefinition &p_model,
                                      const std::vector<torchfea::api::StaticResult> &p_results,
                                      const DesignVariables &p_design, const at::Tensor &p_leaf);

    private:
        std::filesystem::path m_folder;
#ifdef _WIN32
        void *m_child = nullptr;   ///< Owned process handle.
        void *m_request = nullptr; ///< Parent's pipe writer.
        void *m_reply = nullptr;   ///< Parent's pipe reader.
#else
        int m_child = 0;    ///< Spawned process ID.
        int m_request = -1; ///< Parent's pipe writer.
        int m_guard = -1;   ///< Read end retained to prevent SIGPIPE when the child exits.
        int m_reply = -1;   ///< Parent's pipe reader.
#endif

        /// Start the helper with private notifications independent of user output.
        void start();

        /// Close the request channel to signal shutdown and reap the child.
        /// @return Child exit status or -1 when unavailable.
        int stop() noexcept;

        /// Publish one request and wait for acknowledgement after the response files close.
        /// @param[in] p_objective Callbacks to validate or evaluate.
        /// @param[in] p_request Optional model and result paths.
        void run(const ObjectiveFunction &p_objective, Json p_request = Json::object());
    };
}
