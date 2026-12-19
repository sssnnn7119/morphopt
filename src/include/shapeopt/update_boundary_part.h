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
        BoundaryPart &m_part;                                              ///< Geometry target owned by Params.
        double m_tolerance = 0;                                            ///< Relaxation set by the active policy.
        double m_max_step_length;                                          ///< Maximum displacement in model units.
        std::vector<std::unique_ptr<BaseObjective>> m_obj_funcs;           ///< Local objective terms.
        std::vector<std::unique_ptr<BaseConstraints>> m_constraints_funcs; ///< Penalties in declaration order.

        /// Bind update limits, objectives and constraints to the declared surfaces.
        ///
        /// @param[in] p_update Boundary update definition.
        /// @param[in] p_part Target of this update.
        UpdaterBoundaryPart(const Json &p_update, BoundaryPart &p_part);

        /// Release frozen sampling data if a solve was interrupted.
        ~UpdaterBoundaryPart() override;

        /// Bind the solved mesh, physical gradient and fixed quadrature for this update.
        ///
        /// @param[in] p_device Evaluation device for the subproblem.
        void reinitialize(const std::string &p_device) override;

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
