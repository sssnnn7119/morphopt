#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace morphopt::detail
{
    /// Spatial index shared by all sample blocks in a shape update.
    class PointLocator
    {
    public:
        /// Build a search tree over a nonempty point cloud.
        /// @param[in] p_positions Packed xyz triplets, copied when the index is built.
        /// @param[in] p_count Number of positions.
        PointLocator(const double *p_positions, std::int64_t p_count);

        /// Find the closest point, breaking equal distances by input order.
        /// @param[in] p_query One xyz triplet in the same coordinate system.
        /// @return Zero-based index of the nearest input position.
        [[nodiscard]] std::int64_t nearest(const double *p_query) const;

    private:
        struct Node
        {
            std::array<double, 3> m_point;
            std::int64_t m_index;
            int m_axis = 0;
        };

        struct Neighbor
        {
            double m_squared_distance;
            std::int64_t m_index;
        };

        std::vector<Node> m_tree;

        /// Partition one subtree of the stored point cloud.
        /// @param[in] p_begin First tree slot.
        /// @param[in] p_end One past the last tree slot.
        void build(std::size_t p_begin, std::size_t p_end);

        /// Refine the closest known neighbor using one subtree.
        /// @param[in] p_nodes Subtree in median order.
        /// @param[in] p_query Cartesian query coordinates.
        /// @param[in] p_best Closest point found before entering this subtree.
        /// @return Best neighbor after visiting the subtree.
        [[nodiscard]] static Neighbor search(std::span<const Node> p_nodes, const double *p_query, Neighbor p_best);
    };

    /// Cartesian vertices and oriented triangles in an indexed surface mesh.
    struct TriangleMesh
    {
        std::vector<std::array<double, 3>> m_vertices;    ///< Cartesian coordinates in vertex order.
        std::vector<std::array<std::int32_t, 3>> m_faces; ///< Zero-based vertex indices in facet winding order.
    };

    /// Read a triangular STL surface and merge coincident vertices.
    /// @param[in] p_path Input mesh path.
    /// @return Indexed mesh preserving the original facet winding.
    [[nodiscard]] TriangleMesh read_stl(const std::filesystem::path &p_path);
}
