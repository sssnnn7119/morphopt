#pragma once

#include "optcore/updaters.h"
#include "simp/objectivefuncs/basefuncs.h"
#include "simp/simpmaterial.h"

namespace morphopt
{
    /// Bounded logit update for a spatially varying material field.
    class UpdaterSIMPMaterial : public BaseUpdater
    {
    public:
        /// Bind the update to a material retained by the model.
        ///
        /// @param[in] p_material Registered SIMP material.
        /// @param[in] p_iterations Inner iteration budget.
        /// @param[in] p_length Maximum absolute logit change.
        /// @param[in] p_strategy Policy for the inner solve.
        /// @param[in] p_if_update Allow changes to this field.
        UpdaterSIMPMaterial(const std::shared_ptr<SIMP_BSPFieldMaterials> &p_material, int p_iterations,
                            double p_length, std::unique_ptr<UpdateStrategy> p_strategy, bool p_if_update = true);

        /// Lock the material for the duration of an operation.
        ///
        /// @return Registered SIMP material.
        [[nodiscard]] std::shared_ptr<SIMP_BSPFieldMaterials> material() const
        {
            return std::static_pointer_cast<SIMP_BSPFieldMaterials>(this->target());
        }

        /// Append an unweighted objective in task order.
        ///
        /// @param[in] p_objective Owned material objective.
        virtual void add_objective(std::unique_ptr<MaterialObjective> p_objective)
        {
            this->m_objectives.push_back(this->register_objective(this->m_objectives, std::move(p_objective)));
        }

        /// Append a penalty in task order.
        ///
        /// @param[in] p_constraint Owned material penalty.
        virtual void add_constraint(std::unique_ptr<MaterialConstraint> p_constraint);

        /// Freeze the current design, gradient and integration rule.
        ///
        /// @param[in] p_device Inner solver device.
        /// @param[in] p_gradient Adjoint gradient with respect to control logits.
        void reinitialize(const std::string &p_device, const at::Tensor &p_gradient) override;

        /// Evaluate one bounded trial without editing the material.
        ///
        /// @param[in] p_x Unbounded trial coordinates.
        /// @param[in] p_probe Reserved for policies with calibration.
        /// @param[in] p_measure Reserved for policies with violation tracking.
        /// @return Sum of objectives followed by raw penalties.
        std::vector<at::Tensor> closure(const at::Tensor &p_x, bool p_probe = false, bool p_measure = false) override;

        /// Solve for a bounded change to the current field.
        ///
        /// @return Accepted increment in control logits.
        at::Tensor update() override;

        /// Commit the accepted change.
        ///
        /// @param[in] p_increment Bounded logit increment.
        void update_variables(const at::Tensor &p_increment) override;

        /// Restore objective history after a previous run.
        ///
        /// @param[in] p_folder Material updater directory.
        /// @param[in] p_step Saved outer step.
        void load(const std::filesystem::path &p_folder, int p_step) override;

        /// Store objective history and movement limits used in the current step.
        ///
        /// @param[in] p_folder Material updater directory.
        /// @param[in] p_step Completed outer step.
        void save(const std::filesystem::path &p_folder, int p_step) const override;

    protected:
        const double m_max_step_length;                                 ///< Absolute movement limit for each control.
        std::vector<std::unique_ptr<MaterialObjective>> m_objectives;   ///< Physical model and regularizers.
        std::vector<std::unique_ptr<MaterialConstraint>> m_constraints; ///< Penalties in task order.
        at::Tensor m_origin;                                            ///< Control logits at the start of the update.
    };
}
