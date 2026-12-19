#include "simp/objectivefuncs/sensitivity.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

/// Verify that the reciprocal approximation touches the physical objective at the current design.
///
/// @return Zero for agreement at the anchor and both signed asymptotes.
int main()
{
    morphopt::Sensitivity model;
    auto origin = at::tensor({-2., 0., 1.}, at::kDouble);
    auto gradient = at::tensor({-1., 0., 2.}, at::kDouble);
    model.initialize(gradient, origin, .5);
    auto trial = origin.clone().requires_grad_(true);
    auto change = model.evaluate(trial);
    auto slope = torch::autograd::grad({change}, {trial}).front();
    if (change.item<double>() != 0 || !slope.equal(gradient))
    {
        throw std::runtime_error("Reciprocal approximation changed the anchor gradient");
    }
    auto half = .25 * gradient.sign();
    if (model.evaluate(origin + half).item<double>() != 1.5 ||
        std::abs(model.evaluate(origin - half).item<double>() + .5) > 1e-14)
    {
        throw std::runtime_error("Wrong reciprocal asymptote");
    }
    return 0;
}
