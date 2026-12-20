#pragma once

#include <ATen/core/Tensor.h>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace morphopt
{
    using Arrays = std::map<std::string, at::Tensor>; ///< Numeric fields indexed by archive name.

    /// Store tensors in a NumPy archive in contiguous CPU order.
    ///
    /// @param[in] p_path Destination archive.
    /// @param[in] p_arrays Numeric fields indexed by name.
    /// @param[in] p_labels Optional ASCII metadata stored as NumPy Unicode arrays.
    void save_npz(const std::filesystem::path &p_path, const Arrays &p_arrays,
                  const std::map<std::string, std::vector<std::string>> &p_labels = {});

    /// Load numeric fields from a NumPy archive, skipping string metadata.
    ///
    /// @param[in] p_path Source archive.
    /// @return Named, owning CPU tensors.
    [[nodiscard]] Arrays load_npz(const std::filesystem::path &p_path);
}
