#pragma once

#include "optcore/modelparams/params.h"
#include "utils/json.h"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace morphopt
{
    /// A named scalar usable in an objective expression or as an observation.
    struct ObjectiveVariable
    {
        using States = std::map<std::string, torchfea::api::StaticSensitivityState>;
        using Scalar = std::function<at::Tensor(const States &, const DesignVariables &)>;
        using Scalars = std::map<std::string, Scalar>;

        /// Flatten and restore the design blocks around one TorchFEA adjoint.
        struct DesignLayout
        {
            const DesignVariables &m_design;
            at::Tensor m_flat = flatten();

            /// Flatten the registered blocks in their original order for TorchFEA.
            [[nodiscard]] at::Tensor flatten() const;

            /// Restore named views, preserving the derivative with respect to the flat leaf.
            [[nodiscard]] DesignVariables unpack(const at::Tensor &p_vector) const;
        };

        /// Requested columns are compact in TorchFEA and retain their task indices in callbacks.
        struct LoadColumns
        {
            std::set<int64_t> m_indices;
            int64_t m_width = 0;
        };

        /// Per-evaluation inputs collected from variables and history observations.
        struct Bindings
        {
            Scalars m_scalars;
            std::vector<std::string> m_observations;
            Json m_request; ///< Callback definitions, empty for a native task.
            std::map<std::string, std::map<std::string, LoadColumns>> m_columns;

            /// Merge individual column requests with whole blocks, preserving native column order.
            [[nodiscard]] std::vector<torchfea::api::JacobianColumn> jacobian_columns(
                const std::vector<torchfea::api::StaticResult> &p_results, const std::vector<std::string> &p_steps,
                const std::vector<std::string> &p_loads);
        };

        virtual ~ObjectiveVariable() = default;

        /// Check any model dependencies specific to this variable.
        virtual void validate(const FEAParams &) const {}

        /// Register one scalar on the native graph or in the shared interpreter request.
        /// @param[in] p_name Unique key used by the expression or the history.
        /// @param[in,out] p_bindings Execution plan for this evaluation.
        virtual void bind(const std::string &p_name, Bindings &p_bindings) const = 0;
    };

    /// A response computed directly on the TorchFEA adjoint graph.
    struct ScalarVariable : ObjectiveVariable
    {
        /// Evaluate this response once, even if several operands refer to it.
        /// @param[in] p_states Equilibria by load case.
        /// @param[in] p_design Named differentiable design blocks.
        /// @return Scalar response with its differentiation graph intact.
        [[nodiscard]] virtual at::Tensor evaluate(const States &p_states, const DesignVariables &p_design) const = 0;

        void bind(const std::string &p_name, Bindings &p_bindings) const override
        {
            p_bindings.m_scalars.emplace(p_name, [this](const States &states, const DesignVariables &design)
                                         { return evaluate(states, design); });
        }
    };
}
