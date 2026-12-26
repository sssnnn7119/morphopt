#pragma once

#include "shapeopt/surfaces/base_surface.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <tuple>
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
    class BspSurface : public ControlPointSurface
    {
    public:
        int m_rows = 0;                ///< Number of axial control rows.
        int m_columns = 0;             ///< Number of distinct circumferential controls per row.
        int m_degree = 3;              ///< Polynomial degree along both axes.
        at::Tensor m_controls;         ///< CPU double control points with shape [rows * columns, 3].
        at::Tensor m_initial_controls; ///< Projected initial positions for fairness compensation.

        /// Read a clamped, circumferentially periodic control net from an NPZ archive.
        ///
        /// @param[in] p_name Part-local name in surface order.
        /// @param[in] p_updatable Include control points in shape updates.
        /// @param[in] p_path Initial surface file written by save().
        /// @param[in] p_seed_size Sampling spacing. The archive determines the control grid and degree.
        /// @return Capped surface with the imported net as its initial design.
        [[nodiscard]] static std::unique_ptr<BspSurface> initialize_from_file(const std::string &p_name,
                                                                              bool p_updatable,
                                                                              const std::filesystem::path &p_path,
                                                                              double p_seed_size);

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

        /// Identify the end regions available for boundary conditions.
        ///
        /// @return True for the two capped ends of the cylinder.
        [[nodiscard]] bool has_caps() const override { return true; }

        /// Collect the boundary nodes of the bottom and head caps.
        ///
        /// @return Sorted volume indices of the two complete end faces.
        [[nodiscard]] Caps cap_nodes() const override;

        void project_volume_nodes(at::Tensor &p_coordinates) const override;

        [[nodiscard]] bool can_follow(const ControlPointSurface &p_source) const override
        {
            return dynamic_cast<const BspSurface *>(&p_source) != nullptr;
        }

        /// Count the points in the periodic control net.
        ///
        /// @return Number of distinct control points, excluding mesh vertices.
        [[nodiscard]] int64_t control_count() const override { return this->m_controls.size(0); }

        /// Copy the accepted control coordinates.
        ///
        /// @return Independent CPU tensor in axial row order.
        [[nodiscard]] at::Tensor control_points() const override { return this->m_controls.clone(); }

        /// Accept an updated control net for the next boundary refresh.
        ///
        /// @param[in] p_points CPU double coordinates in axial row order.
        void set_control_points(const at::Tensor &p_points) override { this->m_controls = p_points; }

        /// Evaluate matched side nodes while preserving the meshed end caps.
        ///
        /// @param[in] p_controls Differentiable control points in axial row order.
        /// @return Physical coordinates in boundary node order.
        [[nodiscard]] at::Tensor map_design_nodes(const at::Tensor &p_controls) const override;

        /// Evaluate inward normals on the side and both caps.
        ///
        /// @param[in] p_controls Differentiable control points in axial row order.
        /// @return Unit normals in boundary node order.
        [[nodiscard]] at::Tensor node_normals(const at::Tensor &p_controls) const override;

        void prepare_samples(ShapeSamples &p_samples, const at::Device &p_device, bool p_fairness) const override;

        /// Mesh the closed BRep and match the side nodes to the current control net.
        ///
        /// @param[in] p_checkpoint Optional NPZ control net for the first initialization.
        /// @param[in] p_mesh_size FE boundary spacing, defaulting to the initial control spacing.
        void reinitialize(const std::filesystem::path &p_checkpoint = {}, double p_mesh_size = 0.) override;

        /// Adopt the source topology and transform its reference and current control nets.
        ///
        /// @param[in] p_source Initialized B-spline surface.
        /// @param[in] p_relation Rigid transform from source to follower.
        void follow(const ControlPointSurface &p_source, const SurfaceRelationConstraint &p_relation) override;

        /// Archive the current control net and knot vectors.
        ///
        /// @param[in] p_path Destination NPZ checkpoint.
        void save(const std::filesystem::path &p_path) const override;

        /// Compute the six basis stencils on a structured parameter grid.
        ///
        /// @param[in] p_rows Axial samples including both ends.
        /// @param[in] p_columns Circumferential samples including the seam once.
        /// @return Indices [support, samples] and weights [6, support, samples] for value, u, v, uu, uv and vv.
        [[nodiscard]] virtual std::tuple<at::Tensor, at::Tensor> basis(int p_rows, int p_columns) const;

        /// Register a projection in execution order.
        ///
        /// @param[in] p_constraint Symmetry or periodicity relation on the current net.
        virtual void add_constraint(BspConstraint p_constraint);

        /// Enforce end conditions and registered symmetries on a proposed control net.
        ///
        /// @param[in] p_controls Absolute trial positions in control order.
        /// @param[in] p_reference Optional reference positions already on the trial device.
        /// @return Differentiable projected positions on the trial device.
        [[nodiscard]] virtual at::Tensor project(const at::Tensor &p_controls,
                                                 const at::Tensor &p_reference = {}) const;

    protected:
        using ControlPointSurface::ControlPointSurface;

        /// Construct a derived surface from an archived control net using the initialize_from_file parameters.
        BspSurface(const std::string &p_name, bool p_updatable, const std::filesystem::path &p_path,
                   double p_seed_size);

        /// Construct a derived surface from a cylinder using the initialize_cylinder parameters.
        BspSurface(const std::string &p_name, bool p_updatable, double p_r0, double p_length, double p_seed_size,
                   int p_num_u_ratio = 1, int p_num_v_ratio = 1, int p_degree = 3,
                   std::array<double, 3> p_init_location = {}, double p_perturbation_l = -1.);

        [[nodiscard]] const char *checkpoint_extension() const override { return ".npz"; }

        static constexpr int m_guard = 5;         ///< Number of rows with fixed axial coordinates at either end.
        std::vector<BspConstraint> m_constraints; ///< Projections in registration order.
        Caps m_caps;                              ///< End faces in local mesh order, including both rims.
        at::Tensor m_side_ids;                    ///< Local rows participating in the design map.
        Basis m_side_basis;                       ///< Position and first derivatives at matched side parameters.

        /// Match boundary nodes to the periodic spline and bind the two independent end selections.
        virtual void match_coordinates();
    };
}
