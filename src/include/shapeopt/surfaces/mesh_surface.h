#pragma once

#include "shapeopt/surfaces/base_surface.h"
#include "shapeopt/surfaces/control_mesh.h"

#include <filesystem>
#include <memory>
#include <vector>

namespace morphopt
{
    /// Fixed triangular boundary with shared vertices and preserved facet winding.
    class MeshSurface final : public BaseSurface
    {
    public:
        std::vector<Point> m_vertices; ///< Coordinates in model units.
        std::vector<Face> m_faces;     ///< Zero-based vertex indices of each oriented triangle.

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
    };
}
