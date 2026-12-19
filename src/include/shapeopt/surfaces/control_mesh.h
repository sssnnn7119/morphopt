#pragma once

#include "shapeopt/surfaces/cpgeo_surface.h"
#include <ATen/core/Tensor.h>
#include <cpgeo.h>
#include <filesystem>
#include <memory>
#include <vector>

namespace morphopt
{
    class BspSurface;
    class MeshSurface;
    namespace fs = std::filesystem;
    using Point = std::array<double, 3>;
    using Face = std::array<int32_t, 3>;
    using Basis = std::unique_ptr<const cpgeo_basis_value, decltype(&cpgeo_basis_value_destroy)>;
    using Snapshot = std::unique_ptr<const cpgeo_snapshot, decltype(&cpgeo_snapshot_destroy)>;

    /// Check an operation on a native control surface.
    /// @param[in] p_status CPGEO return code.
    /// @param[in] p_operation Name used in diagnostics.
    void check_cpgeo(cpgeo_status p_status, const char *p_operation);

    /// Native surface, frozen pre-update state and volume correspondence.
    struct ControlMesh
    {
        std::unique_ptr<cpgeo_surface, decltype(&cpgeo_surface_destroy)> m_model{nullptr, cpgeo_surface_destroy};
        Snapshot m_snapshot{nullptr, cpgeo_snapshot_destroy};
        std::vector<Point> m_evaluated;             ///< Positions at the current reference knots.
        std::vector<std::array<double, 4>> m_disks; ///< Fixed cap centers and radii.
        std::vector<Point> m_reference;             ///< Sample sites on the unit sphere.
        std::vector<Point> m_nodes;                 ///< Corresponding physical points.
        std::vector<Face> m_faces;                  ///< Connectivity in sampling order.
        std::vector<int64_t> m_volume_ids;          ///< Boundary sample to volume node.
        bool m_rebuilt = false;
        std::shared_ptr<BspSurface> m_bsp; ///< Periodic side surface, when using a structured control net.
        at::Tensor m_indices, m_weights;   ///< Frozen BSP samples used by the volume mesh.

        /// Retain the shared vertices and faces of a fixed STL boundary.
        ///
        /// @param[in] p_surface Closed triangular input.
        explicit ControlMesh(const MeshSurface &p_surface);

        /// Identify a fixed triangular input without an interpolation map.
        ///
        /// @return Whether the mesh stores its physical vertices directly.
        [[nodiscard]] bool is_discrete() const { return !m_bsp && !m_model; }

        /// Accumulate triangle area and inward unit normal at each fixed vertex.
        ///
        /// @return Per-vertex integration areas and cavity normals on CPU.
        [[nodiscard]] std::pair<at::Tensor, at::Tensor> vertex_geometry() const;

        /// Sample a periodic surface, closing both ends for tetrahedralization.
        ///
        /// @param[in] p_surface Registered BSP control net.
        /// @param[in] p_checkpoint Optional saved control field.
        ControlMesh(std::shared_ptr<BspSurface> p_surface, const fs::path &p_checkpoint);

        /// Refresh a structured surface at the accepted control positions.
        void sample_bsp();

        /// Count the independent control coordinates before projection.
        ///
        /// @return Number of xyz rows.
        [[nodiscard]] int64_t control_count() const;

        /// Bind an accepted increment to the underlying control mesh.
        ///
        /// @param[in] p_points CPU double control positions in registration order.
        void set_control_points(const at::Tensor &p_points);

        /// Evaluate normal directions on a cavity at the volume boundary nodes.
        ///
        /// @param[in] p_controls Differentiable control positions.
        /// @return Unit normals in volume mapping order.
        at::Tensor node_normals(const at::Tensor &p_controls) const;

        /// Evaluate the structured side and the two fixed cap centers.
        ///
        /// @param[in] p_controls Control coordinates in axial row order.
        /// @return Node coordinates in volume mapping order.
        at::Tensor bsp_points(const at::Tensor &p_controls) const;

        /// Build or restore a control mesh.
        /// @param[in] p_surface Surface parameters.
        /// @param[in] p_checkpoint NPZ file or an empty path for a new surface.
        ControlMesh(const CPGEOSurface &p_surface, const fs::path &p_checkpoint);

        /// Check area balance and resample the surface.
        /// @param[in] p_surface Current parameters.
        /// @param[in] p_first Whether the initial control mesh still needs reconstruction.
        void reinitialize(const CPGEOSurface &p_surface, bool p_first = false);

        /// Evaluate the physical surface at unit reference points.
        /// @param[in] p_points Packed xyz positions.
        /// @param[in] p_count Number of reference points.
        /// @return Corresponding physical points.
        std::vector<Point> evaluate(const double *p_points, std::size_t p_count) const;

        /// Obtain sparse stencils in reference order.
        /// @param[in] p_points Unit reference points.
        /// @param[in] p_order Maximum derivative order.
        /// @return Owned sparse basis table.
        Basis basis(const std::vector<Point> &p_points, cpgeo_basis_order p_order) const;

        /// Copy the control coordinates used at equilibrium.
        /// @return CPU tensor with one xyz row per control.
        at::Tensor control_points() const;

        /// Evaluate the frozen linear basis on the solved sampling sites.
        /// @param[in] p_controls Differentiable control coordinates.
        /// @return Physical boundary coordinates in mesh sampling order.
        at::Tensor map_design_nodes(const at::Tensor &p_controls) const;

        /// Persist the accepted control mesh and fixed caps.
        /// @param[in] p_path Destination archive.
        void save(const fs::path &p_path) const;
    };
}
