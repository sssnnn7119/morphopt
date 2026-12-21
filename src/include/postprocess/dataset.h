#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace morphopt::detail
{
    /// Escape a part, instance or load case name in a VTK XML attribute.
    [[nodiscard]] std::string escape(std::string_view p_text);

    /// Compressed VTK XML payload shared by model snapshots and surface exports.
    struct DataSet
    {
        std::string m_data;

        /// Add one point field and return the XML reference to its compressed blocks.
        template <class T>
        std::string array(std::string_view p_name, int p_components, const T *p_values, size_t p_count);

        /// Publish a complete numerical dataset before its multiblock index.
        void write(const std::filesystem::path &p_path, std::string_view p_type, const std::string &p_body) const;

        /// Store a triangular surface or a control net with its point fields.
        void mesh(const std::filesystem::path &p_path, const double *p_points, size_t p_count, const int32_t *p_cells,
                  size_t p_size, int p_width, const std::string &p_fields = {});
    };
}
