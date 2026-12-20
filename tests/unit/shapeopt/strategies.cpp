#include "shapeopt/strategies.h"
#include "shapeopt/surfaces/shape_samples.h"

#include <stdexcept>

/// Check nearest-control rescaling, per-surface fallback and interior interpolation.
///
/// @return Zero if the original physical derivative and each integration rule agree.
int main()
{
    using namespace morphopt;
    std::vector<ShapeSamples> blocks(3);
    auto &surface = blocks[0];
    surface.m_active = true;
    surface.m_origin = at::tensor({0., 0., 0., 100., 1., 0., 0., 1., 0.}, at::kDouble).view({3, 3});
    surface.m_gradient = at::tensor({3., 4., 0., 0., 0., 2., 0., 0., 0.}, at::kDouble).view({3, 3});
    const auto gradient = surface.m_gradient.clone();
    surface.m_area = at::full({3}, 2., at::kDouble);
    surface.m_faces = at::arange(3, at::kLong).view({1, 3});
    surface.m_quadrature = at::full({3}, 6., at::kDouble);
    // The first query is closest to (0,0,0) only after rescaling the long axis.
    blocks[1].m_origin = at::tensor({60., 0., 0., 0., 1., 0.}, at::kDouble).view({2, 3});
    blocks[1].m_area = at::ones({2}, at::kDouble);
    blocks[2].m_origin = surface.m_origin.narrow(0, 2, 1);
    blocks[2].m_area = at::ones({1}, at::kDouble);
    const auto weighted = SensitivityShapeUpdate{}.weight_samples(blocks);
    if (!at::equal(weighted[0].m_gradient, gradient) ||
        !at::equal(weighted[0].m_area, at::tensor({10., 4., 4.}, at::kDouble)) ||
        !at::equal(weighted[0].m_quadrature, at::tensor({24., 15., 15.}, at::kDouble)) ||
        !at::equal(weighted[1].m_area, at::tensor({5., 5.}, at::kDouble)) || weighted[2].m_area.item<double>() != 1. ||
        !surface.m_area.eq(2.).all().item<bool>() || !surface.m_quadrature.eq(6.).all().item<bool>())
    {
        throw std::runtime_error("Incorrect local sensitivity weights");
    }
}
