#pragma once

#include "shapeopt/surfaces/base_surface.h"

#include <filesystem>
#include <memory>
#include <tuple>
#include <vector>

namespace morphopt
{
    /// Fixed triangular boundary with shared vertices and preserved facet winding.
    class MeshSurface : public BaseSurface
    {
    public:
        /// Store a discrete boundary without registering shape variables.
        ///
        /// @param[in] p_name Part-local surface name.
        /// @param[in] p_vertices Cartesian vertex coordinates.
        /// @param[in] p_faces Triangular connectivity of the closed boundary.
        MeshSurface(const std::string &p_name, std::vector<Point> p_vertices, std::vector<Face> p_faces);

        /// Read an ASCII or binary STL and merge coincident vertices.
        ///
        /// @param[in] p_name Part-local surface name.
        /// @param[in] p_path STL geometry asset.
        /// @return Owned triangular surface ready for registration.
        /// @throws std::runtime_error If the file cannot be read as a triangle mesh.
        [[nodiscard]] static std::unique_ptr<MeshSurface> initialize_from_stl_file(const std::string &p_name,
                                                                                   const std::filesystem::path &p_path);

        /// Count the fixed vertices used in surface integration.
        ///
        /// @return Number of shared vertices.
        [[nodiscard]] int64_t control_count() const override { return static_cast<int64_t>(this->m_nodes.size()); }

        /// Copy the fixed coordinates for integration.
        ///
        /// @return CPU double vertex coordinates with shape [vertices, 3].
        [[nodiscard]] at::Tensor control_points() const override;

        /// Evaluate normals at the fixed boundary nodes.
        ///
        /// @param[in] p_controls Fixed vertices on the requested device.
        /// @return Unit cavity normals on the same device.
        [[nodiscard]] at::Tensor node_normals(const at::Tensor &p_controls) const override;

        void prepare_samples(ShapeSamples &p_samples, const at::Device &p_device, bool p_fairness) const override;

        /// Accumulate triangle area and inward normal at each fixed vertex.
        ///
        /// @return Per-vertex integration areas and cavity normals on CPU.
        [[nodiscard]] std::tuple<at::Tensor, at::Tensor> vertex_geometry() const;
    };
}
