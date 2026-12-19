#include "optcore/quadratichistory.h"
#include "shapeopt/surfaces/npz.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

#include <chrono>
#include <cmath>
#include <stdexcept>

namespace
{
    /// Compare an observation count, surrogate value or gradient against its analytic value.
    ///
    /// @param[in] p_actual Computed value.
    /// @param[in] p_expected Analytic reference.
    void check(double p_actual, double p_expected)
    {
        if (!std::isfinite(p_actual) || std::abs(p_actual - p_expected) > 1.e-10)
        {
            throw std::runtime_error("Signed quadratic objective mismatch: " + std::to_string(p_actual));
        }
    }
}

/// Check sign retention, SR1 denominator rejection, history truncation and restoration.
///
/// @return Zero when the observed objectives agree with their analytic predictions.
int main()
{
    using namespace morphopt;
    const auto folder = std::filesystem::temp_directory_path() /
                        ("morphopt_sr1_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto zero = at::zeros({3}, at::kDouble);
    const auto identity = at::eye(3, at::kDouble);
    const auto x = identity[0], y = identity[1], z = identity[2];
    const std::vector<int64_t> layout{3, 1};
    QuadraticHistory history(2);
    history.save(folder, 0);
    history.load(folder, 0);
    check(history.history_size(), 0);
    history.observe(zero, x, layout);
    check(history(x).item<double>(), 1);
    history.observe(x, 3 * x, layout);
    history.observe(x + y, 3 * x - 4 * y, layout);
    check(history.history_size(), 2);
    const auto trial = (2 * x + 2 * y).requires_grad_(true);
    const auto value = history(trial);
    check(value.item<double>(), -2.);
    const auto gradient = torch::autograd::grad({value}, {trial}).front();
    check((gradient - (5 * x - 8 * y)).norm().item<double>(), 0.);
    history.save(folder, 2);
    const auto state = load_npz(folder / "surrogate_2.npz");
    if (state.at("observed").scalar_type() != at::kBool || !state.at("observed").item<bool>())
    {
        throw std::runtime_error("Invalid quadratic observation flag");
    }

    QuadraticHistory restored(2);
    restored.load(folder, 2);
    check(restored(trial).item<double>(), -2.);
    restored.observe(x + y + z, 3 * x - 4 * y + 6 * z, layout);
    check(restored.history_size(), 2);
    check(restored(2 * x + y + z).item<double>(), 3.);
    check(restored(x + y + 2 * z).item<double>(), 9.);
    // An orthogonal change gives a zero denominator. The observation still becomes the next anchor.
    restored.observe(2 * x + y + z, 3 * x - 3 * y + 6 * z, layout);
    check(restored(2 * x + 2 * y + z).item<double>(), -5.);
    restored.observe(zero, z, {1, 1, 2, 1});
    check(restored.history_size(), 0.);
    check(restored(z).item<double>(), 1.);
    std::filesystem::remove_all(folder);
}
