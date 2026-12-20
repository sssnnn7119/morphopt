#include "optcore/modelparams/parts/box_part.h"

#include "utils/validation.h"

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
        torchfea::api::PartDefinition box_mesh(const std::array<double, 3> &p_dimensions, double p_size, int p_order,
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
            // Both the XYZ table and the flat eight-node connectivity must fit the index type.
            detail::require(step_x <= std::numeric_limits<int64_t>::max() / 8 / (nx + 1), "Box mesh size overflow");
            const auto count = (nx + 1) * step_x;
            std::vector<double> coordinates(count * 3);
            std::vector<int64_t> cells;
            cells.reserve(nx * ny * nz * 8);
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
                            coordinates[row * 3 + axis] = p_dimensions[axis] * index[axis] / n;
                            if (index[axis] == 0 || index[axis] == n)
                            {
                                nodes[side + (index[axis] == n)].push_back(row);
                            }
                            if (cell && (index[axis] == 0 || index[axis] == n - 1))
                            {
                                faces[side + (index[axis] == n - 1)].push_back(cells.size() / 8);
                            }
                        }
                        if (cell)
                        {
                            cells.insert(cells.end(), {row, row + step_x, row + step_x + step_y, row + step_y, row + 1,
                                                       row + step_x + 1, row + step_x + step_y + 1, row + step_y + 1});
                        }
                    }
                }
            }
            torchfea::api::PartDefinition part(torchfea::api::Tensor(coordinates, {count, 3}),
                                               static_cast<uint8_t>(p_order));
            part.set_element("C3D8", torchfea::api::ElementDefinition::c3d8(cells));
            std::vector<int64_t> all(count);
            std::iota(all.begin(), all.end(), int64_t{0});
            part.set_node_set("all", all);
            constexpr std::array labels{"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"};
            constexpr std::array sides{5, 3, 2, 4, 0, 1};
            torchfea::api::SurfaceDefinition exterior;
            for (std::size_t i = 0; i < labels.size(); ++i)
            {
                part.set_node_set(std::string("nodes_") + labels[i], nodes[i]);
                exterior.add_group("C3D8", faces[i], sides[i]);
                torchfea::api::SurfaceDefinition surface;
                surface.add_group("C3D8", faces[i], sides[i]);
                part.set_surface(std::string("surface_") + labels[i], surface);
            }
            part.set_surface(p_exterior, exterior);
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
