#pragma once
#include <ATen/core/Tensor.h>
#include <filesystem>
#include <map>

namespace morphopt
{
    using Arrays = std::map<std::string, at::Tensor>;

    /// Write contiguous CPU arrays as a NumPy archive.
    /// @param[in] p_path Destination archive.
    /// @param[in] p_arrays Numeric fields indexed by name.
    void save_npz(const std::filesystem::path &p_path, const Arrays &p_arrays);

    /// Load the numeric fields of a CPGEO checkpoint.
    /// @param[in] p_path Source archive.
    /// @return Named, owning CPU tensors.
    Arrays load_npz(const std::filesystem::path &p_path);
}
