#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace morphopt::detail
{
    /// Create and sew a periodic B-spline side and two planar caps in the caller's Gmsh session.
    ///
    /// @param[in] p_controls XYZ triples in axial row order.
    /// @param[in] p_rows Number of axial control rows.
    /// @param[in] p_columns Number of distinct controls around each ring.
    /// @param[in] p_degree Polynomial degree on both axes.
    /// @param[in] p_axial Clamped axial knots including multiplicities.
    /// @param[in] p_angular Periodic knots including the extension at both ends.
    /// @return Tag of the synchronized, closed OCC volume.
    int add_bsp_solid(std::span<const double> p_controls, int64_t p_rows, int64_t p_columns, int64_t p_degree,
                      std::span<const double> p_axial, std::span<const double> p_angular);

    /// Triangulate the complete BRep of the current B-spline cylinder in memory.
    ///
    /// @param[in] p_controls XYZ triples in axial row order.
    /// @param[in] p_rows Number of axial control rows.
    /// @param[in] p_columns Number of distinct controls around each ring.
    /// @param[in] p_degree Polynomial degree on both axes.
    /// @param[in] p_mesh_size Target finite-element edge length on all three faces.
    /// @param[out] p_nodes Unique vertices referenced by the surface triangles.
    /// @param[out] p_faces Outward triangles with zero-based indices into p_nodes.
    void mesh_bsp_solid(std::span<const double> p_controls, int p_rows, int p_columns, int p_degree, double p_mesh_size,
                        std::vector<std::array<double, 3>> &p_nodes, std::vector<std::array<int32_t, 3>> &p_faces);
}
