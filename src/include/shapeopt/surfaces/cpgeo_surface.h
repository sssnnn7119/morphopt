#pragma once

#include "shapeopt/mesh_io.h"
#include "shapeopt/surfaces/base_surface.h"
#include "shapeopt/surfaces/cpgeo_constraints.h"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace morphopt
{
    /// Closed triangular control surface with a shared CPGEO symmetry group.
    class CPGEOSurface : public ControlPointSurface
    {
    public:
        detail::TriangleMesh m_initial;                        ///< Control mesh consumed on first initialization.
        std::vector<cpgeo::api::Index> m_fixed;                ///< Initial pinned control indices on both caps.
        std::vector<std::array<double, 4>> m_disks;            ///< Fixed cap centers and radii.
        std::vector<cpgeo::api::AffineTransform> m_generators; ///< Ordered mirror and rotation generators.
        std::optional<cpgeo::api::CPGEO> m_model;              ///< Live model holding the latest accepted controls.
        cpgeo::api::SurfaceSnapshot m_snapshot;                ///< Frozen control state for the current equilibrium.
        std::vector<Point> m_evaluated;                        ///< Physical positions at the current reference knots.
        std::vector<Point> m_reference; ///< Unit-sphere samples corresponding to the boundary nodes.

        /// Register a generator for the joint symmetry projection.
        ///
        /// @param[in] p_constraint Mirror or rotation acting on this surface.
        virtual void add_constraint(const CPGEOSymmetryConstraint &p_constraint)
        {
            this->m_generators.push_back(p_constraint.m_transform);
        }

        /// Load a native CPGEO surface, including its reference knots, fixed points and symmetry.
        ///
        /// @param[in] p_name Part-local name in surface order.
        /// @param[in] p_updatable Include control points in shape updates.
        /// @param[in] p_path Initial surface file written by save().
        /// @param[in] p_seed_size Target spacing for boundary sampling and subsequent reconstruction.
        /// @return Closed surface with the imported model as its initial design.
        [[nodiscard]] static std::unique_ptr<CPGEOSurface> initialize_from_file(const std::string &p_name,
                                                                                bool p_updatable,
                                                                                const std::filesystem::path &p_path,
                                                                                double p_seed_size);

        /// Define a spherical control surface without end caps.
        ///
        /// @param[in] p_name Part-local name in surface order.
        /// @param[in] p_updatable Include control points in shape updates.
        /// @param[in] p_radius Initial radius.
        /// @param[in] p_seed Target spacing of control points.
        /// @param[in] p_location Center of the sphere.
        /// @return Spherical surface ready for registration.
        [[nodiscard]] static std::unique_ptr<CPGEOSurface> initialize_sphere(const std::string &p_name,
                                                                             bool p_updatable, double p_radius,
                                                                             double p_seed,
                                                                             std::array<double, 3> p_location);

        /// Define a cylindrical control surface.
        ///
        /// @param[in] p_name Part-local name in surface order.
        /// @param[in] p_updatable Include control points in shape updates.
        /// @param[in] p_radius Initial radius.
        /// @param[in] p_length Total axial length including both hemispheres for free ends.
        /// @param[in] p_seed Target control spacing, capped at p_radius / 3 for free ends.
        /// @param[in] p_location Center of the bottom disk or the lower pole of a free end.
        /// @param[in] p_perturbation Axial perturbation wavelength.
        /// @param[in] p_fixed Pin planar disks. Free ends form hemispheres of radius p_radius.
        /// @throws std::invalid_argument If free ends require more than the given length.
        /// @return Cylindrical surface ready for registration.
        [[nodiscard]] static std::unique_ptr<CPGEOSurface> initialize_cylinder(const std::string &p_name,
                                                                               bool p_updatable, double p_radius,
                                                                               double p_length, double p_seed,
                                                                               std::array<double, 3> p_location,
                                                                               double p_perturbation, bool p_fixed);

        /// Check whether the surface defines fixed end caps.
        ///
        /// @return True for a cylinder with pinned end controls.
        [[nodiscard]] bool has_caps() const override { return !this->m_disks.empty(); }

        /// Identify the volume nodes supported by fixed controls on each cap.
        ///
        /// @return Sorted bottom and head node indices, empty for an uncapped surface.
        [[nodiscard]] Caps cap_nodes() const override;

        [[nodiscard]] bool can_follow(const ControlPointSurface &p_source) const override
        {
            return dynamic_cast<const CPGEOSurface *>(&p_source) != nullptr;
        }

        /// Build, restore or refresh the surface and its volume boundary samples.
        ///
        /// @param[in] p_checkpoint Optional .cpgeo model for the first initialization.
        /// @param[in] p_mesh_size Target FE spacing for surfaces meshed from a BRep.
        void reinitialize(const std::filesystem::path &p_checkpoint = {}, double p_mesh_size = 0.) override;

        /// Rebuild the control net and resample the volume boundary.
        void reconstruct();

        /// Copy a source surface into the follower frame after reconstruction.
        ///
        /// @param[in] p_source Initialized CPGEO surface with the current topology.
        /// @param[in] p_relation Rigid transformation from the source to this surface.
        void follow(const ControlPointSurface &p_source, const SurfaceRelationConstraint &p_relation) override;

        /// Borrow the reference knots from the current equilibrium.
        ///
        /// @return Flat XYZ rows valid until the next refresh.
        [[nodiscard]] std::span<const double> reference_nodes() const
        {
            return {this->m_snapshot->m_reference_nodes, 3 * this->m_snapshot->m_control_mesh.m_vertex_count};
        }

        /// Borrow the fixed control indices from the current equilibrium.
        ///
        /// @return Indices valid until the next refresh.
        [[nodiscard]] std::span<const cpgeo::api::Index> fixed_indices() const
        {
            const auto &group = *this->m_snapshot->m_options.m_constraints;
            return {group.m_fixed_control_indices, group.m_fixed_count};
        }

        /// Evaluate the live model at unit-sphere sample sites.
        ///
        /// @param[in] p_sites Flat reference coordinates in query order.
        /// @return One physical point per query.
        [[nodiscard]] virtual std::vector<Point> evaluate(std::span<const double> p_sites) const;

        /// Count the controls in the current equilibrium.
        ///
        /// @return Number of XYZ rows before symmetry projection.
        [[nodiscard]] int64_t control_count() const override;

        /// Copy the control coordinates used at equilibrium.
        ///
        /// @return CPU double tensor with one XYZ row per control.
        [[nodiscard]] at::Tensor control_points() const override;

        /// Bind accepted control coordinates to the live model.
        ///
        /// @param[in] p_points CPU double positions in control order.
        void set_control_points(const at::Tensor &p_points) override;

        /// Cache sparse CPGEO stencils grouped by support width on the evaluation device.
        ///
        /// @param[in] p_sites Unit-sphere coordinates in query order.
        /// @param[in] p_second Select (u, v, uu, uv, vv) instead of (position, u, v).
        /// @param[in] p_device Device shared by the fixed stencils and the trial controls.
        /// @return A differentiable map from trial controls to samples in the original query order.
        [[nodiscard]] virtual BasisMap grouped_basis(const std::vector<Point> &p_sites, bool p_second,
                                                     const at::Device &p_device) const;

        /// Evaluate inward unit normals at the sampled boundary nodes.
        ///
        /// @param[in] p_controls Differentiable control positions.
        /// @return Normal vectors in boundary sampling order.
        [[nodiscard]] at::Tensor node_normals(const at::Tensor &p_controls) const override;

        void prepare_samples(ShapeSamples &p_samples, const at::Device &p_device, bool p_fairness) const override;

        /// Evaluate the frozen basis at the solved boundary samples.
        ///
        /// @param[in] p_controls Differentiable control positions.
        /// @return Physical coordinates in boundary sampling order.
        [[nodiscard]] at::Tensor map_design_nodes(const at::Tensor &p_controls) const override;

        /// Archive the accepted controls, knots and symmetry data.
        ///
        /// @param[in] p_path Destination .cpgeo model.
        void save(const std::filesystem::path &p_path) const override { this->m_model->save(p_path); }

    protected:
        using ControlPointSurface::ControlPointSurface;

        /// Construct a derived surface from an archived control net using the initialize_from_file parameters.
        CPGEOSurface(const std::string &p_name, bool p_updatable, const std::filesystem::path &p_path,
                     double p_seed_size);

        /// Construct a derived surface from a sphere using the initialize_sphere parameters.
        CPGEOSurface(const std::string &p_name, bool p_updatable, double p_radius, double p_seed,
                     std::array<double, 3> p_location);

        /// Construct a derived surface from a cylinder using the initialize_cylinder parameters.
        CPGEOSurface(const std::string &p_name, bool p_updatable, double p_radius, double p_length, double p_seed,
                     std::array<double, 3> p_location, double p_perturbation, bool p_fixed);

        [[nodiscard]] const char *checkpoint_extension() const override { return ".cpgeo"; }

    private:
        void refresh_control_mesh();
        void sample_boundary();
    };
}
