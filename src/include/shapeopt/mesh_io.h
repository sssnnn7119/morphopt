#pragma once

#include <array>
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
        /// @param[in] p_positions Packed xyz triplets, copied when the index is built.
        /// @param[in] p_count Number of positions.
        PointLocator(const double *p_positions, std::int64_t p_count);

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
        std::vector<Node> m_tree;

        static void build(std::span<Node> p_nodes);
        static void search(std::span<const Node> p_nodes, const double *p_query, double &p_best, std::int64_t &p_index);
    };

    /// Read a triangular STL surface and merge coincident vertices.
    /// @param[in] p_path Input mesh path.
    /// @param[out] p_vertices Cartesian coordinates.
    /// @param[out] p_faces Zero-based vertex indices in the original facet winding.
    void read_stl(const std::filesystem::path &p_path, std::vector<std::array<double, 3>> &p_vertices,
                  std::vector<std::array<std::int32_t, 3>> &p_faces);
}
