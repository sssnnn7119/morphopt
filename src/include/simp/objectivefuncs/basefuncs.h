#pragma once

#include <ATen/core/Tensor.h>

#include <filesystem>
#include <string>

namespace morphopt
{
    class SIMP_BSPFieldMaterials;

    /// Physical objective or regularizer acting on candidate material controls.
    class MaterialObjective
    {
    public:
        std::string m_name; ///< Objective name with its registration suffix.

        /// Identify the objective before registration.
        ///
        /// @param[in] p_name Objective class name.
        explicit MaterialObjective(std::string p_name) : m_name(std::move(p_name)) {}

        /// Release the objective through the owning updater.
        virtual ~MaterialObjective() = default;

        /// Bind design-dependent inputs for this subproblem.
        ///
        /// @param[in] p_gradient Physical derivative in logit coordinates.
        /// @param[in] p_cps Initial field controls.
        /// @param[in] p_length Absolute movement limit.
        virtual void initialize([[maybe_unused]] const at::Tensor &p_gradient, [[maybe_unused]] const at::Tensor &p_cps,
                                [[maybe_unused]] double p_length)
        {
        }

        /// Evaluate a trial design.
        ///
        /// @param[in] p_cps Flattened control logits.
        /// @return Differentiable scalar objective.
        [[nodiscard]] virtual at::Tensor evaluate(const at::Tensor &p_cps) const = 0;

        /// Store persistent objective history.
        ///
        /// @param[in] p_folder Objective checkpoint directory.
        /// @param[in] p_step Completed optimization step.
        virtual void save([[maybe_unused]] const std::filesystem::path &p_folder, [[maybe_unused]] int p_step) const {}

        /// Restore persistent objective history.
        ///
        /// @param[in] p_folder Objective checkpoint directory.
        /// @param[in] p_step Saved optimization step.
        virtual void load([[maybe_unused]] const std::filesystem::path &p_folder, [[maybe_unused]] int p_step) {}
    };

    /// Penalty evaluated on one candidate material field.
    class MaterialConstraint
    {
    public:
        const std::string m_name; ///< Constraint type used in the optimizer log.

        /// Name a material penalty.
        ///
        /// @param[in] p_name Constraint type.
        explicit MaterialConstraint(std::string p_name) : m_name(std::move(p_name)) {}

        /// Release the penalty through the owning updater.
        virtual ~MaterialConstraint() = default;

        /// Cache mesh-dependent data for this subproblem.
        ///
        /// @param[in] p_material Current material field.
        /// @param[in] p_device Device for trial evaluations.
        virtual void initialize([[maybe_unused]] const SIMP_BSPFieldMaterials &p_material,
                                [[maybe_unused]] const at::Device &p_device)
        {
        }

        /// Evaluate the raw penalty for one trial.
        ///
        /// @param[in] p_cps Flattened control logits.
        /// @return Differentiable scalar loss.
        [[nodiscard]] virtual at::Tensor evaluate(const at::Tensor &p_cps) const = 0;
    };
}
