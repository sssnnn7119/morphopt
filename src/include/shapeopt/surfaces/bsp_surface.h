#pragma once

#include "shapeopt/surfaces/base_surface.h"

#include <array>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace morphopt
{
    /// Reflect the control net across y = 0 or z = offset.
    struct BspMirrorConstraint
    {
        std::string m_plane = "xz"; ///< Coordinate plane, xz or xy.
        double m_offset = 0;        ///< Axial displacement of the xy plane.
    };

    /// Reflect the control net about its axial midpoint.
    struct BspZMirrorConstraint
    {
    };

    /// Couple opposite axial rows with a circumferential reflection.
    struct BspZAntisymmetryConstraint
    {
    };

    /// Repeat one axial block between the fixed end regions.
    struct BspZPeriodicityConstraint
    {
        int m_periods = 2; ///< Number of translated axial blocks.
    };

    /// Copy one sector around the global z axis.
    struct BspRotationalSymmetryConstraint
    {
        int m_order = 2; ///< Number of angular sectors.
    };

    using BspConstraint = std::variant<BspMirrorConstraint, BspZMirrorConstraint, BspZAntisymmetryConstraint,
                                       BspZPeriodicityConstraint, BspRotationalSymmetryConstraint>;

    /// Cylindrical B-spline surface with clamped axial and periodic circumferential knots.
    class BspSurface final : public ControlPointSurface
    {
    public:
        int m_rows = 0;                ///< Number of axial control rows.
        int m_columns = 0;             ///< Number of distinct circumferential controls per row.
        int m_degree = 3;              ///< Polynomial degree along both axes.
        at::Tensor m_controls;         ///< CPU double control points with shape [rows * columns, 3].
        at::Tensor m_initial_controls; ///< Projected initial positions for fairness compensation.

        /// Construct a cylindrical control net with an optional radial perturbation.
        ///
        /// @param[in] p_name Surface registration name.
        /// @param[in] p_updatable Include the field in shape optimization.
        /// @param[in] p_r0 Reference radius.
        /// @param[in] p_length Axial length.
        /// @param[in] p_seed_size Requested control spacing.
        /// @param[in] p_num_u_ratio Required divisor of the circumferential control count.
        /// @param[in] p_num_v_ratio Number of repeated axial blocks, one for ordinary cylinders.
        /// @param[in] p_degree Polynomial degree along each axis.
        /// @param[in] p_init_location Center of the lower end cap.
        /// @param[in] p_perturbation_l Axial perturbation wavelength, disabled when nonpositive.
        /// @return Cylindrical surface with its control net ready for registration.
        [[nodiscard]] static std::unique_ptr<BspSurface> initialize_cylinder(
            const std::string &p_name, bool p_updatable, double p_r0, double p_length, double p_seed_size,
            int p_num_u_ratio = 1, int p_num_v_ratio = 1, int p_degree = 3, std::array<double, 3> p_init_location = {},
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
        using ControlPointSurface::ControlPointSurface;

        static constexpr int m_guard = 5;         ///< Number of rows with fixed axial coordinates at either end.
        std::vector<BspConstraint> m_constraints; ///< Projections in registration order.
    };
}
