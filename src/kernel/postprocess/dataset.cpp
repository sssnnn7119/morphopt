#include "postprocess/dataset.h"
#include "postprocess/snapshots.h"
#include "utils/platform.h"
#include "utils/validation.h"

#include <zlib.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <type_traits>

namespace morphopt::detail
{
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

    template <class T>
    std::string DataSet::array(std::string_view p_name, int p_components, const T *p_values, size_t p_count)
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
            std::is_same_v<T, double> ? "Float64" : "Int32", escape(p_name), p_components, p_count / p_components,
            offset);
    }

    template std::string DataSet::array<double>(std::string_view, int, const double *, size_t);
    template std::string DataSet::array<int32_t>(std::string_view, int, const int32_t *, size_t);

    void DataSet::write(const std::filesystem::path &p_path, std::string_view p_type, const std::string &p_body) const
    {
        auto xml = std::format(
            R"(<VTKFile type="{}" version="1.0" byte_order="LittleEndian" header_type="UInt64" compressor="vtkZLibDataCompressor">{}<AppendedData encoding="raw">_)",
            p_type, p_body);
        xml += m_data;
        xml += "</AppendedData></VTKFile>";
        detail::publish(p_path, xml);
    }

    void DataSet::mesh(const std::filesystem::path &p_path, const double *p_points, size_t p_count,
                       const int32_t *p_cells, size_t p_size, int p_width, const std::string &p_fields)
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
                p_count, p_width == 3 ? p_size : 0, p_width == 2 ? p_size : 0, p_fields, points, kind, cells, ends,
                kind));
    }
}

namespace morphopt
{
    void ContourMesh::save(const std::filesystem::path &p_path) const
    {
        detail::DataSet data;
        auto fields = data.array("U", 3, m_displacements.data(), m_displacements.size());
        for (const auto &[name, values] : m_fields)
        {
            fields += data.array(name, 1, values.data(), values.size());
        }
        data.mesh(p_path, m_points.data(), m_points.size() / 3, m_triangles.data(), m_triangles.size() / 3, 3, fields);
    }
}
