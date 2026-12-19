#include "shapeopt/mesh_io.h"

#include "optcore/platform.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>

namespace morphopt::detail
{
    /// Each median splits its contiguous subtree along the widest coordinate.
    void PointLocator::build(std::span<Node> p_nodes)
    {
        if (p_nodes.size() < 2)
        {
            return;
        }
        auto low = p_nodes.front().m_point, high = low;
        for (const auto &node : p_nodes)
        {
            for (int i = 0; i < 3; ++i)
            {
                low[i] = std::min(low[i], node.m_point[i]);
                high[i] = std::max(high[i], node.m_point[i]);
            }
        }
        int axis = 0;
        for (int i = 1; i < 3; ++i)
        {
            if (high[i] - low[i] > high[axis] - low[axis])
            {
                axis = i;
            }
        }
        const auto mid = p_nodes.size() / 2;
        std::nth_element(p_nodes.begin(), p_nodes.begin() + mid, p_nodes.end(),
                         [axis](const Node &a, const Node &b) { return a.m_point[axis] < b.m_point[axis]; });
        p_nodes[mid].m_axis = axis;
        build(p_nodes.first(mid));
        build(p_nodes.subspan(mid + 1));
    }

    /// Search the other side only if its splitting plane intersects the current best sphere.
    void PointLocator::search(std::span<const Node> p_nodes, const double *p_query, double &p_best,
                              std::int64_t &p_index)
    {
        if (p_nodes.empty())
        {
            return;
        }
        const auto mid = p_nodes.size() / 2;
        const auto &node = p_nodes[mid];
        double distance = 0.;
        for (int i = 0; i < 3; ++i)
        {
            const double delta = p_query[i] - node.m_point[i];
            distance += delta * delta;
        }
        if (distance < p_best || (distance == p_best && node.m_index < p_index))
        {
            p_best = distance;
            p_index = node.m_index;
        }
        const double split = p_query[node.m_axis] - node.m_point[node.m_axis];
        auto first = p_nodes.first(mid), second = p_nodes.subspan(mid + 1);
        if (split > 0.)
        {
            std::swap(first, second);
        }
        search(first, p_query, p_best, p_index);
        if (split * split <= p_best)
        {
            search(second, p_query, p_best, p_index);
        }
    }

    PointLocator::PointLocator(const double *p_positions, std::int64_t p_count)
    {
        if (!p_positions || p_count <= 0)
        {
            throw std::invalid_argument("Expected a non-empty point cloud");
        }
        m_tree.reserve(p_count);
        for (std::int64_t i = 0; i < p_count; ++i)
        {
            const auto *xyz = p_positions + 3 * i;
            if (!std::isfinite(xyz[0]) || !std::isfinite(xyz[1]) || !std::isfinite(xyz[2]))
            {
                throw std::invalid_argument("Expected finite point coordinates");
            }
            m_tree.push_back({{xyz[0], xyz[1], xyz[2]}, i});
        }
        build(m_tree);
    }

    std::int64_t PointLocator::nearest(const double *p_query) const
    {
        if (!p_query || !std::isfinite(p_query[0]) || !std::isfinite(p_query[1]) || !std::isfinite(p_query[2]))
        {
            throw std::invalid_argument("Expected a finite query point");
        }
        double best = std::numeric_limits<double>::infinity();
        std::int64_t index = 0;
        search(m_tree, p_query, best, index);
        return index;
    }

    namespace
    {
        // Both STL encodings use single-precision coordinates before coincident vertices are merged.
        using Vertex = std::array<float, 3>;
        using Triangle = std::array<std::int32_t, 3>;

        struct VertexHash
        {
            std::size_t operator()(const Vertex &p_vertex) const
            {
                std::size_t seed = 0;
                for (float x : p_vertex)
                {
                    seed ^= std::hash<float>{}(x) + 0x9e3779b9u + (seed << 6) + (seed >> 2);
                }
                return seed;
            }
        };

        /// Binary STL encodes counts and IEEE-754 coordinates in little-endian order.
        std::uint32_t word(const unsigned char *p_data)
        {
            return p_data[0] | (std::uint32_t(p_data[1]) << 8) | (std::uint32_t(p_data[2]) << 16) |
                   (std::uint32_t(p_data[3]) << 24);
        }
    }

    void read_stl(const std::filesystem::path &p_path, std::vector<std::array<double, 3>> &p_vertices,
                  std::vector<Triangle> &p_faces)
    {
        std::ifstream file(p_path, std::ios::binary | std::ios::ate);
        const auto invalid = [&] { return std::runtime_error("Cannot read STL surface: " + utf8(p_path)); };
        const std::streamoff size = file.tellg();
        if (size <= 0)
        {
            throw invalid();
        }
        std::vector<std::array<double, 3>> vertices;
        std::vector<Triangle> faces;
        std::unordered_map<Vertex, std::int32_t, VertexHash> indices;
        const auto add = [&](const std::array<Vertex, 3> &facet)
        {
            Triangle face;
            for (int i = 0; i < 3; ++i)
            {
                const auto &v = facet[i];
                if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
                {
                    throw invalid();
                }
                const auto [entry, inserted] = indices.try_emplace(v, vertices.size());
                if (inserted)
                {
                    if (vertices.size() >= std::numeric_limits<std::int32_t>::max())
                    {
                        throw std::runtime_error("STL vertex count exceeds the mesh index range");
                    }
                    vertices.push_back({v[0], v[1], v[2]});
                }
                face[i] = entry->second;
            }
            if (face[0] != face[1] && face[1] != face[2] && face[2] != face[0])
            {
                faces.push_back(face);
            }
        };

        // A binary header may start with "solid". The count and fixed record size disambiguate it.
        unsigned char count[4]{};
        if (size >= 84)
        {
            file.seekg(80);
            file.read(reinterpret_cast<char *>(count), sizeof(count));
        }
        const auto n = word(count);
        std::array<Vertex, 3> facet;
        if (size == 84 + 50LL * n)
        {
            faces.reserve(n);
            for (std::uint32_t i = 0; i < n; ++i)
            {
                unsigned char record[50];
                if (!file.read(reinterpret_cast<char *>(record), sizeof(record)))
                {
                    throw invalid();
                }
                // Skip the stored normal and the trailing attribute field.
                const auto *data = record + 12;
                for (auto &v : facet)
                {
                    for (auto &x : v)
                    {
                        x = std::bit_cast<float>(word(data));
                        data += 4;
                    }
                }
                add(facet);
            }
        }
        else
        {
            file.seekg(0);
            file.imbue(std::locale::classic());
            std::string token;
            const auto expect = [&](std::string_view keyword)
            {
                if (!(file >> token) || token != keyword)
                {
                    throw invalid();
                }
            };
            while (file >> token)
            {
                if (token != "solid")
                {
                    throw invalid();
                }
                file.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
                while (file >> token && token == "facet")
                {
                    expect("normal");
                    float ignored;
                    file >> ignored >> ignored >> ignored;
                    expect("outer");
                    expect("loop");
                    for (auto &v : facet)
                    {
                        expect("vertex");
                        file >> v[0] >> v[1] >> v[2];
                    }
                    expect("endloop");
                    expect("endfacet");
                    add(facet);
                }
                if (!file || token != "endsolid")
                {
                    throw invalid();
                }
                file.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
            }
        }
        if (faces.empty() || file.bad())
        {
            throw invalid();
        }
        p_vertices = std::move(vertices);
        p_faces = std::move(faces);
    }
}
