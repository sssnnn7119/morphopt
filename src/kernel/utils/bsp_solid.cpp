#include "utils/bsp_solid.h"

#include "utils/gmsh.h"
#include "utils/validation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace morphopt::detail
{
    using gmsh::Buffer;
    using gmsh::call;

    namespace
    {
        /// Distinct knot values and their multiplicities on a single parametric axis.
        struct Knots
        {
            std::vector<double> m_values;
            std::vector<int> m_counts;

            explicit Knots(std::span<const double> p_knots)
            {
                for (const auto value : p_knots)
                {
                    require(std::isfinite(value) && (m_values.empty() || value >= m_values.back()),
                            "Invalid spline knot sequence");
                    if (m_values.empty() || value != m_values.back())
                    {
                        m_values.push_back(value);
                        m_counts.push_back(1);
                    }
                    else
                    {
                        ++m_counts.back();
                    }
                }
                require(m_values.size() >= 2, "Incomplete spline knot sequence");
            }
        };

        /// Add the three faces before OCC sewing replaces their independent end curves.
        std::array<int, 3> cylinder(std::span<const double> p_controls, int64_t p_rows, int64_t p_columns,
                                    int64_t p_degree, std::span<const double> p_axial,
                                    std::span<const double> p_angular)
        {
            require(p_degree > 0 && p_rows > p_degree && p_columns > p_degree &&
                        p_rows <= std::numeric_limits<int>::max() && p_columns <= std::numeric_limits<int>::max() &&
                        p_controls.size() == size_t(p_rows) * p_columns * 3 &&
                        p_axial.size() == size_t(p_rows + p_degree + 1) &&
                        p_angular.size() == size_t(p_columns + 2 * p_degree + 1),
                    "Inconsistent B-spline control net or knot vectors");
            // OCC extends the periodic knot vector itself outside the base interval.
            const Knots axial(p_axial);
            const Knots angular(p_angular.subspan(p_degree, p_columns + 1));
            std::vector<int> tags;
            std::vector<int> temporary;
            tags.reserve(size_t(p_rows) * (p_columns + 1));
            temporary.reserve(2 * size_t(p_rows) * p_columns);
            // Gmsh expects the axial index to vary fastest.
            for (int64_t j = 0; j < p_columns; ++j)
            {
                for (int64_t i = 0; i < p_rows; ++i)
                {
                    const auto xyz = p_controls.data() + 3 * (i * p_columns + j);
                    require(std::isfinite(xyz[0]) && std::isfinite(xyz[1]) && std::isfinite(xyz[2]),
                            "Invalid spline pole coordinates");
                    const auto tag = call(gmshModelOccAddPoint, xyz[0], xyz[1], xyz[2], 0., -1);
                    tags.push_back(tag);
                    temporary.insert(temporary.end(), {0, tag});
                }
            }
            // Repeat the first column to close the periodic seam.
            for (int64_t i = 0; i < p_rows; ++i)
            {
                tags.push_back(tags[i]);
            }
            const auto side =
                call(gmshModelOccAddBSplineSurface, tags.data(), tags.size(), int(p_rows), -1, int(p_degree),
                     int(p_degree), nullptr, 0, axial.m_values.data(), axial.m_values.size(), angular.m_values.data(),
                     angular.m_values.size(), axial.m_counts.data(), axial.m_counts.size(), angular.m_counts.data(),
                     angular.m_counts.size(), nullptr, 0, 0);
            const auto cap = [&](int64_t end)
            {
                std::vector<int> ring;
                ring.reserve(p_columns + 1);
                for (int64_t j = 0; j <= p_columns; ++j)
                {
                    ring.push_back(tags[j * p_rows + end]);
                }
                const int edge = call(gmshModelOccAddBSpline, ring.data(), ring.size(), -1, int(p_degree), nullptr, 0,
                                      angular.m_values.data(), angular.m_values.size(), angular.m_counts.data(),
                                      angular.m_counts.size());
                const int loop = call(gmshModelOccAddCurveLoop, &edge, 1, -1);
                return call(gmshModelOccAddPlaneSurface, &loop, 1, -1);
            };
            const std::array faces{side, cap(0), cap(p_rows - 1)};
            call(gmshModelOccRemove, temporary.data(), temporary.size(), 0);
            return faces;
        }
    }

    int add_bsp_solid(std::span<const double> p_controls, int64_t p_rows, int64_t p_columns, int64_t p_degree,
                      std::span<const double> p_axial, std::span<const double> p_angular)
    {
        call(gmshOptionSetNumber, "General.Terminal", 0.);
        call(gmshModelAdd, "MorphOpt");
        const auto faces = cylinder(p_controls, p_rows, p_columns, p_degree, p_axial, p_angular);
        const int shell = call(gmshModelOccAddSurfaceLoop, faces.data(), faces.size(), -1, 1);
        const int solid = call(gmshModelOccAddVolume, &shell, 1, -1);
        double volume = 0.;
        call(gmshModelOccGetMass, 3, solid, &volume);
        require(std::isfinite(volume) && volume > 0., "The fitted shell does not enclose a positive volume");

        // Sewing creates replacement faces. Remove the original collection before meshing or export.
        std::vector<int> originals;
        for (const auto face : faces)
        {
            originals.insert(originals.end(), {2, face});
        }
        call(gmshModelOccRemove, originals.data(), originals.size(), 1);
        call(gmshModelOccSynchronize);

        // A positive mass alone does not guarantee closure. All sewn face boundaries must cancel.
        const int entity[] = {3, solid};
        Buffer<int> sewn, edges;
        call(gmshModelGetBoundary, entity, 2, &sewn.data, &sewn.size, 1, 0, 0);
        require(sewn.size, "The fitted BSP shell has no faces");
        call(gmshModelGetBoundary, sewn.data, sewn.size, &edges.data, &edges.size, 1, 0, 0);
        require(!edges.size, "The fitted BSP shell has open edges");
        return solid;
    }

    void mesh_bsp_solid(std::span<const double> p_controls, int p_rows, int p_columns, int p_degree, double p_mesh_size,
                        std::vector<std::array<double, 3>> &p_nodes, std::vector<std::array<int32_t, 3>> &p_faces)
    {
        require(std::isfinite(p_mesh_size) && p_mesh_size > 0, "Invalid BSP mesh size");
        require(p_degree > 0 && p_rows > p_degree && p_columns > p_degree, "Invalid B-spline dimensions");
        // Match the clamped and periodic knots stored by BspSurface::save.
        std::vector<double> axial(p_rows + p_degree + 1), angular(p_columns + 2 * p_degree + 1);
        for (int i = -p_degree; i <= p_rows; ++i)
        {
            axial[i + p_degree] = std::clamp(double(i) / (p_rows - p_degree), 0., 1.);
        }
        for (int j = -p_degree; j <= p_columns + p_degree; ++j)
        {
            angular[j + p_degree] = double(j) / p_columns;
        }

        const gmsh::Session session;
        const int solid = add_bsp_solid(p_controls, p_rows, p_columns, p_degree, axial, angular);
        call(gmshModelMeshSetOutwardOrientation, solid);
        call(gmshOptionSetNumber, "Mesh.MeshSizeMin", p_mesh_size);
        call(gmshOptionSetNumber, "Mesh.MeshSizeMax", p_mesh_size);
        // TorchFEA promotes the shared volume edges to quadratic order after tetrahedralization.
        call(gmshModelMeshGenerate, 2);

        Buffer<size_t> elements, connectivity;
        call(gmshModelMeshGetElementsByType, 2, &elements.data, &elements.size, &connectivity.data, &connectivity.size,
             -1, 0, 1);
        require(elements.size && connectivity.size == 3 * elements.size, "Invalid BSP surface triangles");

        // Gmsh tags may be sparse. Only vertices referenced by triangles belong to the closed shell.
        std::unordered_map<size_t, int32_t> rows;
        for (const auto tag : std::span(connectivity.data, connectivity.size))
        {
            rows.try_emplace(tag, -1);
        }
        Buffer<size_t> tags;
        Buffer<double> xyz, parameters;
        call(gmshModelMeshGetNodes, &tags.data, &tags.size, &xyz.data, &xyz.size, &parameters.data, &parameters.size,
             -1, -1, 0, 0);
        require(xyz.size == 3 * tags.size, "Invalid BSP surface vertices");
        p_nodes.clear();
        p_nodes.reserve(rows.size());
        for (size_t i = 0; i < tags.size; ++i)
        {
            if (const auto it = rows.find(tags.data[i]); it != rows.end())
            {
                it->second = static_cast<int32_t>(p_nodes.size());
                p_nodes.push_back({xyz.data[3 * i], xyz.data[3 * i + 1], xyz.data[3 * i + 2]});
            }
        }
        require(p_nodes.size() == rows.size(), "Incomplete BSP surface vertices");
        p_faces.resize(elements.size);
        for (size_t i = 0; i < elements.size; ++i)
        {
            const auto *triangle = connectivity.data + 3 * i;
            p_faces[i] = {rows.at(triangle[0]), rows.at(triangle[1]), rows.at(triangle[2])};
        }
    }
}
