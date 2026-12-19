#pragma once

#include "shapeopt/surfaces/base_surface.h"
#include "shapeopt/surfaces/bsp_constraints.h"

#include <array>
#include <vector>

namespace morphopt
{
    /// Cylindrical B-spline surface with clamped axial and periodic circumferential knots.
    class BspSurface final : public ControlPointSurface
    {
    public:
        int m_rows = 0;                ///< Number of axial control rows.
        int m_columns = 0;             ///< Number of distinct circumferential controls per row.
        int m_degree = 3;              ///< Polynomial degree along both axes.
        double m_init_size = 0;        ///< Initial control spacing and reference sampling size.
        at::Tensor m_controls;         ///< CPU double control points with shape [rows * columns, 3].
        at::Tensor m_initial_controls; ///< Projected initial positions for fairness compensation.

        /// Name the control net before constructing or restoring it.
        ///
        /// @param[in] p_name Surface registration name.
        /// @param[in] p_updatable Include the field in shape optimization.
        explicit BspSurface(const std::string &p_name, bool p_updatable = true)
            : ControlPointSurface(p_name, p_updatable)
        {
        }

        /// Construct a cylindrical control net with an optional radial perturbation.
        ///
        /// @param[in] p_r0 Reference radius.
        /// @param[in] p_length Axial length.
        /// @param[in] p_seed_size Requested control spacing.
        /// @param[in] p_num_u_ratio Required divisor of the circumferential control count.
        /// @param[in] p_num_v_ratio Number of repeated axial blocks, one for ordinary cylinders.
        /// @param[in] p_degree Polynomial degree along each axis.
        /// @param[in] p_init_location Center of the lower end cap.
        /// @param[in] p_perturbation_l Axial perturbation wavelength, disabled when nonpositive.
        void initialize_cylinder(double p_r0, double p_length, double p_seed_size, int p_num_u_ratio = 1,
                                 int p_num_v_ratio = 1, int p_degree = 3, std::array<double, 3> p_init_location = {},
                                 double p_perturbation_l = -1.);

        /// Compute the six basis stencils on a structured parameter grid.
        ///
        /// @param[in] p_rows Axial samples including both ends.
        /// @param[in] p_columns Circumferential samples including the seam once.
        /// @return Indices [support, samples] and weights [6, support, samples] for value, u, v, uu, uv and vv.
        [[nodiscard]] std::pair<at::Tensor, at::Tensor> basis(int p_rows, int p_columns) const;

        /// Register a projection in execution order.
        ///
        /// @param[in] p_constraint Symmetry or periodicity relation on the current net.
        void add_constraint(BspConstraint p_constraint);

        /// Enforce end conditions and registered symmetries on a proposed control net.
        ///
        /// @param[in] p_controls Absolute trial positions in control order.
        /// @param[in] p_reference Optional reference positions already on the trial device.
        /// @return Differentiable projected positions on the trial device.
        [[nodiscard]] at::Tensor project(const at::Tensor &p_controls, const at::Tensor &p_reference = {}) const;

    private:
        static constexpr int m_guard = 5;         ///< Number of rows with fixed axial coordinates at either end.
        std::vector<BspConstraint> m_constraints; ///< Projections in registration order.
    };
}
