#include "postprocess/snapshots.h"

#include "optcore/objfunc.h"
#include "shapeopt/boundary_part.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "simp/simpmaterial.h"
#include "utils/json.h"
#include "utils/platform.h"
#include "utils/tensor.h"
#include "utils/validation.h"

#include <ATen/ATen.h>
#include <zlib.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <tuple>
#include <unordered_set>

namespace morphopt
{
    namespace
    {
        /// Escape user-provided part, instance and load case names in XML attributes.
        std::string escape(std::string_view p_text)
        {
            std::string result;
            for (const char ch : p_text)
            {
                switch (ch)
                {
                case '&':
                    result += "&amp;";
                    break;
                case '<':
                    result += "&lt;";
                    break;
                case '>':
                    result += "&gt;";
                    break;
                case '"':
                    result += "&quot;";
                    break;
                default:
                    result += ch;
                }
            }
            return result;
        }

        /// Serialize numerical arrays in the appended binary section of a VTP or VTI file.
        struct DataSet
        {
            std::string m_data;

            /// Add one field and return the XML reference to its compressed blocks.
            template <class T>
            std::string array(std::string_view p_name, int p_components, const T *p_values, size_t p_count)
            {
                static_assert(std::endian::native == std::endian::little);
                static_assert(std::is_same_v<T, double> || std::is_same_v<T, int32_t>);
                constexpr size_t block_size = 262144;
                const size_t bytes = p_count * sizeof(T);
                const size_t blocks = (bytes + block_size - 1) / block_size;
                // Each array starts with the block count, nominal size, last size and compressed sizes.
                std::vector<uint64_t> header{blocks, block_size, bytes % block_size};
                header.resize(3 + blocks);
                const auto offset = m_data.size();
                m_data.resize(offset + header.size() * sizeof(uint64_t));
                for (size_t i = 0; i < blocks; ++i)
                {
                    const auto begin = i * block_size;
                    const auto size = static_cast<uLong>(std::min(bytes - begin, block_size));
                    auto capacity = compressBound(size);
                    const auto end = m_data.size();
                    m_data.resize(end + capacity);
                    const int status = compress2(reinterpret_cast<Bytef *>(m_data.data() + end), &capacity,
                                                 reinterpret_cast<const Bytef *>(p_values) + begin, size, Z_BEST_SPEED);
                    detail::require(status == Z_OK, "Cannot compress snapshot data");
                    header[3 + i] = capacity;
                    m_data.resize(end + capacity);
                }
                std::memcpy(m_data.data() + offset, header.data(), header.size() * sizeof(uint64_t));
                return std::format(
                    R"(<DataArray type="{}" Name="{}" NumberOfComponents="{}" NumberOfTuples="{}" format="appended" offset="{}"/>)",
                    std::is_same_v<T, double> ? "Float64" : "Int32", escape(p_name), p_components,
                    p_count / p_components, offset);
            }

            /// Publish a complete numerical dataset before its multiblock index.
            void write(const fs::path &p_path, std::string_view p_type, const std::string &p_body) const
            {
                auto xml = std::format(
                    R"(<VTKFile type="{}" version="1.0" byte_order="LittleEndian" header_type="UInt64" compressor="vtkZLibDataCompressor">{}<AppendedData encoding="raw">_)",
                    p_type, p_body);
                xml += m_data;
                xml += "</AppendedData></VTKFile>";
                detail::publish(p_path, xml);
            }

            /// Store a triangular surface or a control net with its point fields.
            void mesh(const fs::path &p_path, const double *p_points, size_t p_count, const int32_t *p_cells,
                      size_t p_size, int p_width, const std::string &p_fields = {})
            {
                std::vector<int32_t> offsets(p_size);
                for (size_t i = 0; i < p_size; ++i)
                {
                    offsets[i] = static_cast<int32_t>((i + 1) * p_width);
                }
                const auto points = array("Points", 3, p_points, 3 * p_count);
                const auto cells = array("connectivity", 1, p_cells, p_width * p_size);
                const auto ends = array("offsets", 1, offsets.data(), offsets.size());
                const auto kind = p_width == 3 ? "Polys" : "Lines";
                write(
                    p_path, "PolyData",
                    std::format(
                        R"(<PolyData><Piece NumberOfPoints="{}" NumberOfPolys="{}" NumberOfLines="{}" NumberOfVerts="0" NumberOfStrips="0"><PointData>{}</PointData><Points>{}</Points><{}>{}{}</{}></Piece></PolyData>)",
                        p_count, p_width == 3 ? p_size : 0, p_width == 2 ? p_size : 0, p_fields, points, kind, cells,
                        ends, kind));
            }
        };

        /// Write the sampled boundary and one line per unique edge of the control mesh.
        ///
        /// @param[in] p_part Boundary meshes in surface registration order.
        /// @param[in] p_file Allocate a path and XML entry for each dataset.
        /// @return XML entries for the sampled surfaces followed by their control nets.
        [[nodiscard]] std::string boundary(const BoundaryPart &p_part, const auto &p_file)
        {
            std::string entries;
            int layer = 0;
            for (const auto &surface : p_part.m_surfaceinterfaces)
            {
                const auto [path, entry] = p_file(layer++, surface->m_name, ".vtp");
                entries += entry;
                if (const auto *cpgeo = dynamic_cast<const CPGEOSurface *>(surface.get()))
                {
                    const auto &net = cpgeo->m_snapshot->m_control_mesh;
                    DataSet{}.mesh(path, cpgeo->m_evaluated.front().data(), cpgeo->m_evaluated.size(), net.m_triangles,
                                   net.m_triangle_count, 3);
                }
                else
                {
                    DataSet{}.mesh(path, surface->m_nodes.front().data(), surface->m_nodes.size(),
                                   surface->m_faces.front().data(), surface->m_faces.size(), 3);
                }
            }
            for (std::size_t i = 0; i < p_part.m_surfaceinterfaces.size(); ++i)
            {
                const auto &surface = p_part.m_surfaceinterfaces[i];
                const auto *bsp = dynamic_cast<const BspSurface *>(surface.get());
                const auto *cpgeo = dynamic_cast<const CPGEOSurface *>(surface.get());
                if (!bsp && !cpgeo)
                {
                    continue;
                }
                const auto [path, entry] = p_file(layer++, "net_" + std::to_string(i), ".vtp");
                entries += entry;
                std::vector<int32_t> edges;
                if (bsp)
                {
                    const int cols = bsp->m_columns;
                    for (int row = 0; row < bsp->m_rows; ++row)
                    {
                        for (int col = 0; col < cols; ++col)
                        {
                            const int a = row * cols + col;
                            edges.insert(edges.end(), {a, row * cols + (col + 1) % cols});
                            if (row + 1 < bsp->m_rows)
                            {
                                edges.insert(edges.end(), {a, a + cols});
                            }
                        }
                    }
                    DataSet{}.mesh(path, bsp->m_controls.data_ptr<double>(), bsp->m_controls.size(0), edges.data(),
                                   edges.size() / 2, 2);
                    continue;
                }
                const auto &net = cpgeo->m_snapshot->m_control_mesh;
                // Preserve the first occurrence of each undirected edge in triangle order.
                std::unordered_set<uint64_t> seen;
                seen.reserve(net.m_triangle_count * 3 / 2);
                edges.reserve(net.m_triangle_count * 3);
                for (size_t face = 0; face < net.m_triangle_count; ++face)
                {
                    const auto *triangle = net.m_triangles + 3 * face;
                    for (int j = 0; j < 3; ++j)
                    {
                        const auto [a, b] = std::minmax(triangle[j], triangle[(j + 1) % 3]);
                        if (seen.insert((uint64_t(a) << 32) | uint32_t(b)).second)
                        {
                            edges.insert(edges.end(), {a, b});
                        }
                    }
                }
                DataSet{}.mesh(path, net.m_vertices, net.m_vertex_count, edges.data(), edges.size() / 2, 2);
            }
            return entries;
        }

        /// Save physical density on its uniform sampling grid, including the full-density scale.
        void density(const SIMP_BSPFieldMaterials &p_material, const fs::path &p_path)
        {
            const auto &bounds = p_material.m_bounding_box;
            const auto &size = p_material.m_bsp_size;
            const auto extent = std::format("0 {} 0 {} 0 {}", 2 * size[0] - 2, 2 * size[1] - 2, 2 * size[2] - 2);
            const auto spacing = [&](int i) { return (bounds[2 * i + 1] - bounds[2 * i]) / (2 * size[i] - 2); };
            const auto values = p_material.density_grid().cpu().contiguous();
            const double maximum = p_material.mumax();
            DataSet data;
            const auto scale = data.array("density_max", 1, &maximum, 1);
            const auto field = data.array("density", 1, values.data_ptr<double>(), values.numel());
            data.write(
                p_path, "ImageData",
                std::format(
                    R"(<ImageData WholeExtent="{}" Origin="{} {} {}" Spacing="{} {} {}"><FieldData>{}</FieldData><Piece Extent="{}"><PointData Scalars="density">{}</PointData></Piece></ImageData>)",
                    extent, bounds[0], bounds[2], bounds[4], spacing(0), spacing(1), spacing(2), scale, extent, field));
        }
    }

    void ContourMesh::save(const fs::path &p_path) const
    {
        DataSet data;
        auto fields = data.array("U", 3, m_displacements.data(), m_displacements.size());
        for (const auto &[name, values] : m_fields)
        {
            fields += data.array(name, 1, values.data(), values.size());
        }
        data.mesh(p_path, m_points.data(), m_points.size() / 3, m_triangles.data(), m_triangles.size() / 3, 3, fields);
    }

    void save_snapshot(const Params &p_params, ObjectiveFunction &p_objective, const fs::path &p_log, int p_step)
    {
        const auto stem = std::format("iteration_{:06}", p_step);
        const auto folder = p_log / "views" / stem;
        fs::create_directories(folder);
        auto index = Json::object();
        std::string parts, materials, displacements;
        int file_count = 0, part_count = 0, material_count = 0, instance_count = 0;
        const auto file = [&](int p_index, std::string_view p_name, std::string_view p_extension)
        {
            const auto filename = std::format("{}_{}{}", stem, file_count++, p_extension);
            return std::tuple{folder / filename, std::format(R"(<DataSet index="{}" name="{}" file="{}/{}"/>)", p_index,
                                                             escape(p_name), stem, filename)};
        };
        const auto block = [](int i, const std::string &name, const std::string &children)
        { return std::format(R"(<Block index="{}" name="{}">{}</Block>)", i, escape(name), children); };
        for (const auto &component : p_params.m_geometry.interfaces())
        {
            if (const auto *part = dynamic_cast<const BoundaryPart *>(component.get()))
            {
                parts += block(part_count++, part->m_name, block(0, "BoundaryPart", boundary(*part, file)));
            }
            for (const auto &instance : component->instances())
            {
                auto assembly = p_objective.m_fe->get_assembly();
                const auto &solved = assembly.get_instance(instance.m_name);
                const auto &surface = assembly.get_part(component->m_name).get_surface(Part::m_exterior_name);
                auto triangles = to_aten(surface.get_triangle_mesh()).cpu().contiguous();
                auto nodes = to_aten(solved.get_nodes()).cpu();
                std::vector<int32_t> compact(nodes.size(0), -1);
                std::vector<int64_t> indices;
                std::vector<int32_t> faces;
                faces.reserve(triangles.numel());
                const auto *data = triangles.data_ptr<int64_t>();
                for (int64_t i = 0; i < triangles.numel(); ++i)
                {
                    auto &index = compact.at(data[i]);
                    if (index < 0)
                    {
                        index = indices.size();
                        indices.push_back(data[i]);
                    }
                    faces.push_back(index);
                }
                auto ids = at::tensor(indices, at::kLong);
                auto points = nodes.index_select(0, ids).contiguous();

                DataSet data_file;
                std::string fields;
                for (const auto &name : p_params.m_feamodel.m_steps)
                {
                    const auto &result = p_objective.m_fe->get_solver().get_result(name);
                    assembly.apply(nullptr, result.get_work_condition(), 1.);
                    auto [begin, end] = assembly.get_rgc_slice(instance.m_name);
                    auto displacement = to_aten(assembly.gc_to_rgc(result.get_gc()))
                                            .narrow(0, begin, end - begin)
                                            .reshape({-1, 3})
                                            .index_select(0, ids)
                                            .contiguous();

                    fields += data_file.array("U_" + name, 3, displacement.data_ptr<double>(), displacement.numel());
                    index[name].push_back(instance.m_name);
                }
                const auto [path, entry] = file(instance_count++, instance.m_name, ".vtp");
                data_file.mesh(path, points.data_ptr<double>(), points.size(0), faces.data(), triangles.size(0), 3,
                               fields);
                displacements += entry;
            }
        }
        for (const auto &component : p_params.m_materials.interfaces())
        {
            if (const auto *material = dynamic_cast<const SIMP_BSPFieldMaterials *>(component.get()))
            {
                const auto [path, entry] = file(0, "mesh_0", ".vti");
                density(*material, path);
                materials += block(material_count++, material->m_name, block(0, "SIMP_BSPFieldMaterials", entry));
            }
        }
        std::string scene =
            R"(<VTKFile type="vtkMultiBlockDataSet" version="1.0" byte_order="LittleEndian"><vtkMultiBlockDataSet>)";
        int i = 0;
        if (!parts.empty())
        {
            scene += block(i++, "Part", parts);
        }
        if (!materials.empty())
        {
            scene += block(i++, "Material", materials);
        }
        scene += block(i, "Displacement", displacements);
        scene += "</vtkMultiBlockDataSet></VTKFile>";
        detail::publish(folder / "load_cases.json", index.dump());
        detail::publish(folder.parent_path() / (stem + ".vtm"), scene);
    }
}
