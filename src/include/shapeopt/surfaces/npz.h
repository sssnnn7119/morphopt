#pragma once
#include <ATen/core/Tensor.h>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace morphopt
{
    using Arrays = std::map<std::string, at::Tensor>;

    /// Write contiguous CPU arrays as a NumPy archive.
    /// @param[in] p_path Destination archive.
    /// @param[in] p_arrays Numeric fields indexed by name.
    /// @param[in] p_labels Optional ASCII metadata stored as NumPy Unicode arrays.
    void save_npz(const std::filesystem::path &p_path, const Arrays &p_arrays,
                  const std::map<std::string, std::vector<std::string>> &p_labels = {});

    /// Load the numeric fields of a CPGEO checkpoint.
    /// @param[in] p_path Source archive.
    /// @return Named, owning CPU tensors.
    Arrays load_npz(const std::filesystem::path &p_path);
}
