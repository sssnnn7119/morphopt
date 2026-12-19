#include "shapeopt/objectivefuncs/boundarys.h"
#include "shapeopt/surfaces/grouped_basis.h"

#include <torch/csrc/autograd/autograd.h>

#include <cmath>
#include <stdexcept>

namespace
{
    /// Compare a scalar penalty or derivative against its closed form.
    ///
    /// @param[in] p_value Measured result.
    /// @param[in] p_expected Analytic value.
    void check(double p_value, double p_expected)
    {
        if (!std::isfinite(p_value) || std::abs(p_value - p_expected) > 1e-9)
        {
            throw std::runtime_error("Incorrect cylindrical boundary penalty");
        }
    }
}

/// Verify radial and axial violations, calibration slopes and fixed-surface exclusion.
///
/// @return Zero on success.
int main()
{
    using namespace morphopt;
    std::vector<ShapeSamples> blocks(2);
    blocks[0].m_active = true;
    blocks[0].m_area = at::tensor({2., 3.}, at::kDouble);
    blocks[1].m_active = false;
    blocks[1].m_area = at::ones({1}, at::kDouble);
    auto moving = at::tensor({.54, .72, -.05, 0., 1.1, 1.05}, at::kDouble).view({2, 3}).requires_grad_(true);
    const auto fixed = at::tensor({0., 0., 10.}, at::kDouble).view({1, 3});
    const std::vector<at::Tensor> controls{moving, fixed};
    GeometryValues values{blocks, controls, controls, {}};
    MinRadius bore(1.);
    const auto inner = bore(values, 0., false, true);
    check(bore.m_barrier.m_peak, 2.);
    check(inner.item<double>(), 16.);
    const auto gradient = torch::autograd::grad({inner}, {moving}).front();
    check(gradient[0][0].item<double>(), -288.);
    check(gradient[0][1].item<double>(), -384.);
    check(gradient[1].norm().item<double>(), 0.);
    MinRadius probe(.925);
    check(probe(values, 0., true, false).item<double>(), 3.);
    check(probe(values, .25, false, false).item<double>(), 2. * .4 * .4 * .4);
    Cylinder envelope(1., 1., 0.);
    const auto outer = envelope(values, 0., false, true);
    check(outer.item<double>(), 2. + 3. * (8. + 1.));
    check(envelope.m_barrier.m_peak, 2.);
    const auto axial = torch::autograd::grad({outer}, {moving}).front();
    check(axial[0][2].item<double>(), -120.);
    check(axial[1][2].item<double>(), 180.);
}
