#pragma once

#include "optcore/modelparams/baseparam.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace morphopt
{
    class SurfaceRelationConstraint;
    struct ShapeSamples;
    namespace fs = std::filesystem;

    using Point = std::array<double, 3>;
    using Face = std::array<std::int32_t, 3>;

    /// A registered boundary with its current triangulation and volume correspondence.
    class BaseSurface : public BaseModelComponent
    {
    public:
        using Caps = std::array<std::vector<int64_t>, 2>; ///< Bottom and head node sets in volume order.

        bool m_is_follower = false;        ///< Coordinates are determined by another surface.
        bool m_is_updatable;               ///< Include this surface in the design variables.
        bool m_rebuilt = false;            ///< The control net was reconstructed for this solve.
        std::vector<Point> m_nodes;        ///< Physical boundary vertices in sampling order.
        std::vector<Face> m_faces;         ///< Oriented triangle indices into the boundary vertices.
        std::vector<int64_t> m_volume_ids; ///< Volume node corresponding to each boundary vertex.

        /// Identify surfaces that provide named end selections.
        ///
        /// @return Whether both end caps are present.
        [[nodiscard]] virtual bool has_caps() const { return false; }

        /// Resolve the two end selections after volume meshing.
        ///
        /// @return Volume rows on the bottom and head, empty for an uncapped surface.
        [[nodiscard]] virtual Caps cap_nodes() const { return {}; }

        /// Project the matched volume nodes onto the exact boundary where required.
        /// @param[in,out] p_coordinates All volume nodes, indexed by m_volume_ids.
        virtual void project_volume_nodes([[maybe_unused]] at::Tensor &p_coordinates) const {}

        /// Count the points used by the shape subproblem.
        ///
        /// @return Number of control points or fixed vertices.
        [[nodiscard]] virtual int64_t control_count() const = 0;

        /// Copy the point coordinates at the solved configuration.
        ///
        /// @return CPU double tensor with one xyz row per control or fixed vertex.
        [[nodiscard]] virtual at::Tensor control_points() const = 0;

        /// Populate the quadrature and projection data for one shape subproblem.
        /// @param[in,out] p_samples Block with active flags and the physical gradient already attached.
        /// @param[in] p_device Device for the frozen samples.
        /// @param[in] p_fairness Whether a penalty needs curvature derivatives.
        virtual void prepare_samples(ShapeSamples &p_samples, const at::Device &p_device, bool p_fairness) const = 0;

        /// Evaluate cavity normals at the volume boundary.
        ///
        /// @param[in] p_controls Control coordinates or fixed vertices.
        /// @return Unit normals in boundary sampling order.
        [[nodiscard]] virtual at::Tensor node_normals(const at::Tensor &p_controls) const = 0;

    protected:
        /// Assign the part-local surface name and update flag.
        ///
        /// @param[in] p_name Name determined by surface order.
        /// @param[in] p_updatable Whether the surface participates in shape updates.
        BaseSurface(const std::string &p_name, bool p_updatable);
    };

    /// Surface whose geometry is parameterized by a control net.
    class ControlPointSurface : public BaseSurface
    {
    public:
        /// A fixed-width map from control coordinates to surface samples.
        struct Basis
        {
            at::Tensor m_indices; ///< Control indices in [support, sample] order.
            at::Tensor m_weights; ///< Fixed weights in [component, support, sample] order.

            /// Gather the control field once and accumulate repeated indices in backward.
            ///
            /// @param[in] p_controls Differentiable coordinates in [control, xyz] order.
            /// @return Values in [sample, component, xyz] order matching the input weights.
            [[nodiscard]] at::Tensor operator()(const at::Tensor &p_controls) const;
        };

        /// A reusable map for one fixed stencil or multiple CPGEO support widths.
        using BasisMap = std::function<at::Tensor(const at::Tensor &)>;

        double m_init_size; ///< Initial control spacing and reference sampling size.

        /// Initialize or refresh the surface for the next solve.
        ///
        /// @param[in] p_checkpoint Optional archived control net for the first solve after resume.
        /// @param[in] p_mesh_size Target FE spacing for surfaces meshed from a BRep.
        virtual void reinitialize(const fs::path &p_checkpoint = {}, double p_mesh_size = 0.) = 0;

        /// Check whether the source uses a compatible control representation.
        [[nodiscard]] virtual bool can_follow(const ControlPointSurface &p_source) const = 0;

        /// Refresh this registered follower after its source has been sampled.
        ///
        /// @param[in] p_source Initialized surface accepted by can_follow().
        /// @param[in] p_relation Rigid transformation from source to follower.
        virtual void follow(const ControlPointSurface &p_source, const SurfaceRelationConstraint &p_relation) = 0;

        /// Map a differentiable design to the frozen sampling sites.
        ///
        /// @param[in] p_controls Trial control coordinates.
        /// @return Physical coordinates in boundary sampling order.
        [[nodiscard]] virtual at::Tensor map_design_nodes(const at::Tensor &p_controls) const = 0;

        /// Commit an accepted control net.
        ///
        /// @param[in] p_points CPU double coordinates in control order.
        virtual void set_control_points(const at::Tensor &p_points) = 0;

        /// Name the checkpoint used for both saving and resuming this surface.
        ///
        /// @param[in] p_index Part-local surface index.
        /// @param[in] p_step Completed iteration, or zero for the initial design.
        /// @return File name relative to the part's geometry directory.
        [[nodiscard]] std::string checkpoint_name(std::size_t p_index, int p_step) const
        {
            return "Surface-" + std::to_string(p_index) + "_iter-" + std::to_string(p_step) + checkpoint_extension();
        }

        /// Save the accepted control net for a later restart.
        ///
        /// @param[in] p_path Destination checkpoint file.
        virtual void save(const fs::path &p_path) const = 0;

    protected:
        /// Set the common properties of a control surface.
        ///
        /// @param[in] p_name Part-local surface name.
        /// @param[in] p_updatable Include control points in shape updates.
        /// @param[in] p_size Target spacing in model units.
        ControlPointSurface(const std::string &p_name, bool p_updatable, double p_size);

    private:
        /// @return File extension of the surface's native checkpoint format.
        [[nodiscard]] virtual const char *checkpoint_extension() const = 0;
    };
}
