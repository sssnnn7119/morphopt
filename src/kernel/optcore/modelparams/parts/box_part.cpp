#include "optcore/modelparams/parts/box_part.h"

#include <part/elements/dimension3/c3d8.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace morphopt
{
    namespace
    {
        /// Construct the base mesh with the original row order and local side numbers.
        ///
        /// @param[in] p_dimensions Positive XYZ extents.
        /// @param[in] p_size Maximum cell width.
        /// @param[in] p_order Interpolation order, one or two.
        /// @param[in] p_exterior Exterior surface combining all boundary faces.
        /// @return Structured hexahedral part definition.
        torchfea::PartDefinition box_mesh(const std::array<double, 3> &p_dimensions, double p_size, int p_order,
                                          const std::string &p_exterior)
        {
            detail::require(std::isfinite(p_size) && p_size > 0, "Invalid mesh_size");
            detail::require(p_order == 1 || p_order == 2, "Invalid mesh_order");
            std::array<int64_t, 3> divisions{};
            for (int i = 0; i < 3; ++i)
            {
                const auto size = p_dimensions[i];
                detail::require(size > 0 && std::isfinite(size) && size / p_size < std::numeric_limits<int>::max(),
                                "Invalid box dimensions");
                divisions[i] = std::max<int64_t>(2, std::ceil(size / p_size));
            }
            const auto [nx, ny, nz] = divisions;
            const auto step_y = nz + 1;
            const auto step_x = (ny + 1) * step_y;
            detail::require(step_x <= std::numeric_limits<int64_t>::max() / (nx + 1), "Box mesh size overflow");
            const auto count = (nx + 1) * step_x;
            auto points = at::empty({count, 3}, at::kDouble);
            auto coordinates = points.accessor<double, 2>();
            std::vector<std::vector<int64_t>> cells;
            cells.reserve(nx * ny * nz);
            std::array<std::vector<int64_t>, 6> nodes, faces;
            for (int64_t i = 0; i <= nx; ++i)
            {
                for (int64_t j = 0; j <= ny; ++j)
                {
                    for (int64_t k = 0; k <= nz; ++k)
                    {
                        const auto row = i * step_x + j * step_y + k;
                        const std::array index{i, j, k};
                        const bool cell = i < nx && j < ny && k < nz;
                        for (int axis = 0; axis < 3; ++axis)
                        {
                            const int side = 2 * axis;
                            const auto n = divisions[axis];
                            coordinates[row][axis] = p_dimensions[axis] * index[axis] / n;
                            if (index[axis] == 0 || index[axis] == n)
                            {
                                nodes[side + (index[axis] == n)].push_back(row);
                            }
                            if (cell && (index[axis] == 0 || index[axis] == n - 1))
                            {
                                faces[side + (index[axis] == n - 1)].push_back(cells.size());
                            }
                        }
                        if (cell)
                        {
                            cells.push_back({row, row + step_x, row + step_x + step_y, row + step_y, row + 1,
                                             row + step_x + 1, row + step_x + step_y + 1, row + step_y + 1});
                        }
                    }
                }
            }
            torchfea::PartDefinition part(torchfea::PartParameters(points), static_cast<uint8_t>(p_order));
            part.add_element(torchfea::C3D8Definition(std::move(cells)), "C3D8");
            std::vector<int64_t> all(count);
            std::iota(all.begin(), all.end(), int64_t{0});
            part.add_node_set(std::move(all), "all");
            constexpr std::array labels{"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"};
            constexpr std::array sides{5, 3, 2, 4, 0, 1};
            torchfea::SurfaceDefinition exterior;
            for (std::size_t i = 0; i < labels.size(); ++i)
            {
                part.add_node_set(std::move(nodes[i]), std::string("nodes_") + labels[i]);
                exterior.m_groups.push_back({"C3D8", std::move(faces[i]), sides[i]});
                part.add_surface(torchfea::SurfaceDefinition({exterior.m_groups.back()}),
                                 std::string("surface_") + labels[i]);
            }
            part.add_surface(std::move(exterior), p_exterior);
            return part;
        }
    }

    BoxPart::BoxPart(std::string p_name, std::string p_exterior, double p_length, double p_height, double p_depth,
                     double p_mesh_size, int p_order, std::vector<Instance> p_instances)
        : FixedPart(
              std::move(p_name), p_exterior.empty() ? "extern" : p_exterior, std::move(p_instances),
              box_mesh({p_length, p_height, p_depth}, p_mesh_size, p_order, p_exterior.empty() ? "extern" : p_exterior))
    {
    }
}
