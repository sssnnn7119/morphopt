#pragma once

#include "shapeopt/surfaces/cpgeo_surface.h"
#include <ATen/core/Tensor.h>
#include <cpgeo.h>
#include <filesystem>
#include <memory>
#include <vector>

namespace morphopt
{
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
