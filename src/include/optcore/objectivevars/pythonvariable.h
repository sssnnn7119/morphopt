#pragma once

#include "optcore/expression.h"

#include <utility>
#include <vector>

namespace morphopt
{
    /// Inline differentiable callback with selected load cases and Jacobian columns.
    struct PythonVariable final : ObjectiveVariable
    {
        /// All callbacks of an objective share one lazily started interpreter.
        class Session
        {
        public:
            Session();
            ~Session();
            Session(const Session &) = delete;
            Session &operator=(const Session &) = delete;

            /// Compile callbacks or evaluate a solved design in the shared interpreter.
            void run(const Json &p_request);

            /// Bind all Python scalars to the mapped model once for this equilibrium.
            /// @param[in] p_bindings Selected columns and user-defined callbacks.
            /// @param[in] p_model Differentiable definition passed to TorchFEA.
            /// @param[in] p_path Solved model used to expose the assembly in Python.
            /// @return Named response evaluator attached to the native adjoint graph.
            [[nodiscard]] Expression::Batch bind(const Bindings &p_bindings,
                                                 const torchfea::api::AssemblyDefinition &p_model,
                                                 const std::filesystem::path &p_path);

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
        };

        std::string m_function;
        std::string m_source;
        std::vector<std::string> m_steps;
        std::vector<std::pair<std::string, std::size_t>> m_loads;

        void validate(const FEAParams &p_fea) const override;
        void bind(const std::string &p_name, Bindings &p_bindings) const override;
    };
}
