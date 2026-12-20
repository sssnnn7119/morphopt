#include "utils/npz.h"

#include <ATen/ATen.h>

#include <filesystem>
#include <random>
#include <stdexcept>

/// Check that a noncontiguous tensor and a scalar survive an NPZ round trip.
///
/// @return Zero when numeric fields keep their shapes and types and labels are skipped.
int main()
{
    using namespace morphopt;
    const auto path =
        std::filesystem::temp_directory_path() / ("morphopt-arrays-" + std::to_string(std::random_device{}()) + ".npz");
    const auto points = at::arange(6, at::kDouble).reshape({2, 3}).t();
    save_npz(path, {{"points", points}, {"step", at::scalar_tensor(7, at::kLong)}}, {{"labels", {"a", "b"}}});
    const auto arrays = load_npz(path);
    std::filesystem::remove(path);
    const auto &step = arrays.at("step");
    const auto &loaded = arrays.at("points");
    if (arrays.size() != 2 || loaded.scalar_type() != at::kDouble || !loaded.equal(points) ||
        step.scalar_type() != at::kLong || step.dim() != 0 || step.item<int64_t>() != 7)
    {
        throw std::runtime_error("Incorrect NPZ round trip");
    }
}
