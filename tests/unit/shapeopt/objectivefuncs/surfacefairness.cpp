#include "shapeopt/boundary_part.h"
#include "shapeopt/objectivefuncs/surfacefairness.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/grouped_basis.h"
#include "shapeopt/surfaces/npz.h"

#include <torch/csrc/autograd/autograd.h>

#include <chrono>
#include <cmath>
#include <stdexcept>

namespace
{
    /// Check a scalar against a closed-form penalty or its derivative.
    ///
    /// @param[in] p_actual Computed scalar.
    /// @param[in] p_expected Analytic reference.
    void check(double p_actual, double p_expected)
    {
        if (!std::isfinite(p_actual) || std::abs(p_actual - p_expected) > 1.e-9)
        {
            throw std::runtime_error("Incorrect B-spline fairness value: " + std::to_string(p_actual));
        }
    }
}

/// Isolate each B-spline fairness measure using a single point with prescribed derivatives.
///
/// @return Zero if all terms and their initial compensation agree.
int main()
{
    using namespace morphopt;
    const BoundaryPart part("part", "surface_0_All", 1., 1);
    auto surface = std::make_shared<BspSurface>("surface_0");
    surface->initialize_cylinder(2., 16., 1.);
    // Identity stencils let the five controls directly prescribe u, v, uu, uv and vv at this sample.
    const auto initial = at::zeros({5, 3}, at::kDouble);
    initial[0][0] = 1.;
    initial[1][1] = 1.;
    initial[2][0] = 34.;
    surface->m_initial_controls = initial;
    std::vector<ShapeSamples> blocks(1);
    auto &block = blocks.front();
    block.m_active = true;
    block.m_bsp = surface;
    block.m_quadrature = at::tensor({2.}, at::kDouble);
    block.m_derivatives.emplace(at::arange(5, at::kLong).view({5, 1}), at::eye(5, at::kDouble).unsqueeze(2));
    block.m_origin = initial.clone();
    block.m_origin[2][0] = 0.; // A resumed design differs from the initial parameterization.
    Fairness fairness(.25);
    fairness.initialize(blocks, part);
    auto evaluate = [&](const at::Tensor &trial)
    {
        const std::vector<at::Tensor> controls{trial};
        return fairness(GeometryValues{blocks, controls, {}, {}}, 0., false, true);
    };
    check(evaluate(initial).item<double>(), 0.);
    auto trial = initial.clone();
    const double target = 34 * std::sqrt(1.25);
    trial[2][0] = target;
    trial.requires_grad_(true);
    const auto variation = evaluate(trial);
    check(variation.item<double>(), 2.);
    const auto gradient = torch::autograd::grad({variation}, {trial}).front();
    check(gradient[2][0].item<double>(), 60 / target);

    auto skew = block.m_origin.clone();
    skew[1][0] = .5;
    skew[1][1] = std::sqrt(.75);
    check(evaluate(skew).item<double>(), 2 * std::pow(2.25, 3));
    auto curved = block.m_origin.clone();
    curved[2][2] = .5;
    check(evaluate(curved).item<double>(), 2.);

    const auto folder =
        std::filesystem::temp_directory_path() /
        ("morphopt_fairness_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fairness.save(folder);
    const auto factors = load_npz(folder / "initial_compensation.npz").at("0");
    check(factors[0][0].item<double>(), .8 / (68 * 68));
    check(factors[1][0].item<double>(), 1. / (24 * 24));
    std::filesystem::remove_all(folder);
}
