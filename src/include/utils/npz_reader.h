#pragma once

#include "utils/validation.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace morphopt::detail
{
    /// Allocate a destination for each validated numeric field. String metadata is skipped.
    /// @param[in] p_path NPZ checkpoint.
    /// @param[in] p_allocate Returns a buffer for the given field name, dtype, dimensions and byte count.
    void read_npz(const std::filesystem::path &p_path,
                  const std::function<void *(const std::string &, const std::string &, const std::vector<int64_t> &,
                                             size_t)> &p_allocate);

    /// Contiguous numeric field for readers which do not require tensors.
    struct NumericArray
    {
        std::string m_type;
        std::vector<std::byte> m_bytes;

        /// Borrow the native values after checking the stored dtype.
        template <class T> [[nodiscard]] std::span<const T> values() const
        {
            static_assert(std::is_same_v<T, double> || std::is_same_v<T, int32_t> || std::is_same_v<T, int64_t> ||
                          std::is_same_v<T, uint16_t>);
            const auto type = std::is_same_v<T, double>    ? "<f8"
                              : std::is_same_v<T, int32_t> ? "<i4"
                              : std::is_same_v<T, int64_t> ? "<i8"
                                                           : "<f2";
            require(m_type == type, "Unexpected dtype in checkpoint");
            return {reinterpret_cast<const T *>(m_bytes.data()), m_bytes.size() / sizeof(T)};
        }

        /// Read one numeric parameter, independent of the number of singleton dimensions.
        template <class T> [[nodiscard]] T scalar() const
        {
            const auto data = values<T>();
            require(data.size() == 1, "Expected a scalar in checkpoint");
            return data.front();
        }
    };

    using NumericArrays = std::map<std::string, NumericArray>;

    /// Load the numeric checkpoint fields into owned storage.
    [[nodiscard]] NumericArrays read_npz(const std::filesystem::path &p_path);
}
