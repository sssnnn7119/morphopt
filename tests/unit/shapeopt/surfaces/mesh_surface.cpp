#include "shapeopt/surfaces/control_mesh.h"
#include "shapeopt/surfaces/mesh_surface.h"

#include <ATen/ATen.h>
#include <bit>
#include <fstream>
#include <random>

namespace
{
    constexpr std::array<morphopt::Point, 4> vertices{{{0., 0., 0.}, {1., 0., 0.}, {0., 1., 0.}, {0., 0., 1.}}};
    constexpr std::array<morphopt::Face, 4> faces{{{0, 2, 1}, {0, 1, 3}, {1, 2, 3}, {0, 3, 2}}};

    /// Write a tetrahedron with repeated facet vertices in either STL encoding.
    ///
    /// @param[in] p_path Temporary STL destination.
    /// @param[in] p_binary Select little-endian binary encoding.
    void write_tetrahedron(const std::filesystem::path &p_path, bool p_binary)
    {
        std::ofstream file(p_path, std::ios::binary);
        file.exceptions(std::ios::failbit | std::ios::badbit);
        if (p_binary)
        {
            const auto write_word = [&](uint32_t p_value)
            {
                for (int shift = 0; shift < 32; shift += 8)
                {
                    file.put(static_cast<char>((p_value >> shift) & 255));
                }
            };
            file << std::string(80, '\0');
            write_word(faces.size());
            for (const auto &face : faces)
            {
                file << std::string(12, '\0');
                for (auto i : face)
                {
                    for (double value : vertices[i])
                    {
                        write_word(std::bit_cast<uint32_t>(static_cast<float>(value)));
                    }
                }
                file.write("\0\0", 2);
            }
            return;
        }
        file << "solid tetrahedron\n";
        for (const auto &face : faces)
        {
            file << "facet normal 0 0 0\nouter loop\n";
            for (auto i : face)
            {
                const auto [x, y, z] = vertices[i];
                file << "vertex " << x << ' ' << y << ' ' << z << '\n';
            }
            file << "endloop\nendfacet\n";
        }
        file << "endsolid tetrahedron\n";
    }
}

/// Check that both STL encodings preserve the closed tetrahedron as a fixed surface.
///
/// @return Zero on success.
int main()
{
    const auto file = std::filesystem::temp_directory_path() /
                      ("morphopt-surface-" + std::to_string(std::random_device{}()) + ".stl");
    for (const bool binary : {false, true})
    {
        write_tetrahedron(file, binary);
        auto surface = morphopt::MeshSurface::initialize_from_stl_file("surface_0", file);
        std::filesystem::remove(file);
        if (surface->m_is_updatable || surface->m_vertices.size() != 4 || surface->m_faces.size() != 4)
        {
            throw std::runtime_error("Expected four shared vertices in a fixed STL mesh");
        }
        morphopt::ControlMesh mesh(*surface);
        const auto [area, normals] = mesh.vertex_geometry();
        if (std::abs(area.sum().item<double>() - (3. + std::sqrt(3.)) / 2.) > 1e-12 ||
            !at::allclose(normals.norm(2, 1), at::ones_like(area)))
        {
            throw std::runtime_error("Invalid STL integration weights or vertex normals");
        }
        for (std::size_t i = 0; i < faces.size(); ++i)
        {
            for (std::size_t j = 0; j < 3; ++j)
            {
                if (surface->m_vertices.at(surface->m_faces[i][j]) != vertices[faces[i][j]])
                {
                    throw std::runtime_error("STL facet winding changed");
                }
            }
        }
    }
    return 0;
}
