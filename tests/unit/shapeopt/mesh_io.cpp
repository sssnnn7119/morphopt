#include "shapeopt/mesh_io.h"

#include <bit>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>

namespace
{
    using namespace morphopt::detail;
    using Vertex = std::array<double, 3>;
    using Face = std::array<std::int32_t, 3>;

    /// Compare the tree with exhaustive search, including ties and a flat cloud.
    void check_locator()
    {
        std::mt19937 generator(942);
        std::uniform_real_distribution<double> random(-5., 5.);
        for (bool planar : {false, true})
        {
            std::vector<double> coordinates(3 * 513);
            for (std::size_t i = 0; i < coordinates.size(); ++i)
            {
                coordinates[i] = planar && i % 3 == 2 ? 0. : random(generator);
            }
            const PointLocator locator(coordinates.data(), coordinates.size() / 3);
            for (int sample = 0; sample < 150; ++sample)
            {
                const Vertex query{random(generator), random(generator), random(generator)};
                double best = std::numeric_limits<double>::infinity();
                std::int64_t expected = -1;
                for (std::size_t i = 0; i < coordinates.size(); i += 3)
                {
                    double distance = 0.;
                    for (int j = 0; j < 3; ++j)
                    {
                        const auto delta = query[j] - coordinates[i + j];
                        distance += delta * delta;
                    }
                    if (distance < best)
                    {
                        best = distance;
                        expected = i / 3;
                    }
                }
                if (locator.nearest(query.data()) != expected)
                {
                    throw std::runtime_error("Incorrect nearest point");
                }
            }
        }
        const double points[]{1., 0., 0., -1., 0., 0., 1., 0., 0.};
        const PointLocator locator(points, 3);
        if (locator.nearest(Vertex{}.data()) != 0 || locator.nearest(points + 6) != 0)
        {
            throw std::runtime_error("Nearest point ties should preserve input order");
        }
    }

    /// Binary headers may look like ASCII. Normals and color attributes are not coordinates.
    std::string binary_stl()
    {
        std::string bytes = "solid binary";
        bytes.resize(80);
        auto append = [&](std::uint32_t word)
        {
            for (int shift = 0; shift < 32; shift += 8)
            {
                bytes.push_back(static_cast<char>((word >> shift) & 255));
            }
        };
        append(3);
        for (const auto &face :
             {std::array<float, 9>{0, 0, 0, 1, 0, 0, 0, 1, 0}, std::array<float, 9>{0, 1, 0, 1, 0, 0, 0, 0, .1f},
              std::array<float, 9>{-0.f, 0, 0, 0, 0, 0, 0, 0, 2}})
        {
            bytes.append(12, '\0');
            for (float coordinate : face)
            {
                append(std::bit_cast<std::uint32_t>(coordinate));
            }
            bytes.append(2, '\1');
        }
        return bytes;
    }

    void check_stl()
    {
        const auto path = std::filesystem::temp_directory_path() /
                          ("morphopt-stl-" + std::to_string(std::random_device{}()) + ".stl");
        std::vector<Vertex> vertices;
        std::vector<Face> faces;
        const auto load = [&](const std::string &data)
        {
            std::ofstream(path, std::ios::binary) << data;
            read_stl(path, vertices, faces);
        };
        const std::string ascii =
            "solid first\r\nfacet normal 0 0 1\r\nouter loop\r\n"
            "vertex 0 0 0\nvertex 1.00000001 0 0\nvertex 0 1 0\nendloop\nendfacet\nendsolid first\n"
            "solid second\nfacet normal 1 0 0\nouter loop\n"
            "vertex 0 1 0\nvertex 1 0 0\nvertex 0 0 1e-1\nendloop\nendfacet\n"
            "facet normal 0 0 0\nouter loop\nvertex -0 0 0\nvertex 0 0 0\nvertex 0 0 2\n"
            "endloop\nendfacet\nendsolid second";
        auto binary = binary_stl();
        for (const auto &data : {ascii, binary})
        {
            load(data);
            if (vertices != std::vector<Vertex>{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, .1f}, {0, 0, 2}} ||
                faces != std::vector<Face>{{0, 1, 2}, {2, 1, 3}})
            {
                throw std::runtime_error("STL vertex merging or winding mismatch");
            }
        }
        binary.pop_back();
        for (const auto &invalid : {binary, ascii.substr(0, ascii.find("endloop")), std::string("solid\nendsolid\n")})
        {
            try
            {
                load(invalid);
                throw std::logic_error("Accepted invalid STL data");
            }
            catch (const std::runtime_error &)
            {
            }
        }
        std::filesystem::remove(path);
    }
}

int main()
{
    check_locator();
    check_stl();
}
