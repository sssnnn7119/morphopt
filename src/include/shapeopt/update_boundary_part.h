#pragma once

#include "optcore/updaters.h"
#include "shapeopt/barriers.h"
#include "shapeopt/boundary_part.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

#include <memory>
#include <vector>

namespace morphopt
{
    struct ShapeSamples;

    /// First-order shape update of one boundary part.
    class UpdaterBoundaryPart : public BaseUpdater
    {
    public:
        double m_tolerance = 0;                                            ///< Relaxation set by the active policy.
        double m_max_step_length;                                          ///< Maximum displacement in model units.
        std::vector<std::unique_ptr<BaseObjective>> m_obj_funcs;           ///< Local objective terms.
        std::vector<std::unique_ptr<BaseConstraints>> m_constraints_funcs; ///< Penalties in declaration order.

        /// Bind a shape subproblem to one registered part.
        ///
        /// @param[in] p_part Target owned by the model.
        /// @param[in] p_iterations Iteration limit per solve.
        /// @param[in] p_length Maximum physical displacement.
        /// @param[in] p_strategy Adaptive scheduling policy.
        UpdaterBoundaryPart(const std::shared_ptr<BoundaryPart> &p_part, int p_iterations, double p_length,
                            std::unique_ptr<UpdateStrategy> p_strategy);

        /// Lock the boundary part supplied to the constructor.
        ///
        /// @return A strong reference valid for the caller's operation.
        [[nodiscard]] std::shared_ptr<BoundaryPart> part() const
        {
            return std::static_pointer_cast<BoundaryPart>(this->target());
        }

        /// Append a physical objective in registration order.
        ///
        /// @param[in] p_objective Owned model of the design change.
        void add_objective(std::unique_ptr<BaseObjective> p_objective);

        /// Restore the objective histories before the next outer iteration.
        ///
        /// @param[in] p_folder Updater directory.
        /// @param[in] p_step Last committed step.
        void load(const std::filesystem::path &p_folder, int p_step) override;

        /// Append one geometric penalty in evaluation order.
        ///
        /// @param[in] p_constraint Owned penalty definition.
        void add_constraint(std::unique_ptr<BaseConstraints> p_constraint);

        /// Register a symmetry generator on its target control surface.
        ///
        /// @param[in] p_constraint Rigid transformation and target index.
        void add_symmetry(const CPGEOSymmetryConstraint &p_constraint);

        /// Release frozen sampling data if a solve was interrupted.
        ~UpdaterBoundaryPart() override;

        /// Bind the solved mesh, physical gradient and fixed quadrature for this update.
        ///
        /// @param[in] p_device Evaluation device for the subproblem.
        /// @param[in] p_gradient Physical derivative in the target coordinates.
        void reinitialize(const std::string &p_device, const at::Tensor &p_gradient) override;

        /// Evaluate the physical derivative and raw penalties without editing the mesh.
        ///
        /// @param[in] p_x Trial increments in control order.
        /// @param[in] p_probe Use the calibration slope.
        /// @param[in] p_measure Record the local peak of each penalty.
        /// @return Scalar terms retaining the current gradient graph.
        std::vector<at::Tensor> closure(const at::Tensor &p_x, bool p_probe = false, bool p_measure = false) override;

        /// Apply the selected policy starting at the current design.
        ///
        /// @return Accepted control increments.
        at::Tensor update() override;

        /// Project the accepted increment, write the controls and release frozen samples.
        ///
        /// @param[in] p_increment Accepted increment in design coordinates.
        void update_variables(const at::Tensor &p_increment) override;

        /// Save step limits in the geometry updater archive.
        ///
        /// @param[in] p_folder Directory for this part.
        /// @param[in] p_step One-based completed step.
        void save(const std::filesystem::path &p_folder, int p_step) const override;

    private:
        std::vector<ShapeSamples> m_blocks; ///< Frozen from reinitialize through update_variables.

        /// Project trial increments onto fixed and mirrored controls.
        ///
        /// @param[in] p_x Unbounded increments in control order.
        /// @return Updated control coordinates, one field per surface.
        std::vector<at::Tensor> controls(const at::Tensor &p_x) const;
    };
}
