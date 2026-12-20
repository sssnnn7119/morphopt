#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/surfaces/shape_samples.h"

#include <torch/csrc/autograd/autograd.h>

namespace
{
    /// Check the transpose identity with dense, partially active and zero quadrature gradients.
    ///
    /// @param[in] p_block Frozen derivative stencils and control coordinates.
    void check_transpose(const morphopt::ShapeSamples &p_block)
    {
        auto x = p_block.m_origin.detach().requires_grad_(true);
        auto samples = p_block.m_derivatives(x);
        auto field = at::sin(at::arange(samples.numel(), samples.options())).view_as(samples);
        for (int pass = 0; pass < 3; ++pass)
        {
            auto gradient = torch::autograd::grad({samples}, {x}, {field}, pass != 2).front();
            if (!at::allclose((x * gradient).sum(), (samples * field).sum(), 1e-10, 1e-9))
            {
                throw std::runtime_error("Derivative stencil transpose mismatch");
            }
            if (pass < 2)
            {
                field.slice(0, pass, samples.size(0), 2).zero_();
            }
        }
    }
}

/// Test the surface projection and the transpose of all five derivative maps.
///
/// @return Zero if each image follows its full rotation and the adjoint agrees.
int main()
{
    using namespace morphopt;
    std::shared_ptr<CPGEOSurface> surface =
        CPGEOSurface::initialize_cylinder("surface_0", true, 4., 10., 1.5, {1., 2., 0.}, -1., true);
    surface->add_constraint(CPGEORotationalSymmetryConstraint({0, 0, 1}, 3, {1., 2., 0.}));
    surface->reinitialize();
    ShapeSamples samples(surface, at::zeros_like(surface->control_points()), at::Device("cpu"), true);
    check_transpose(samples);
    const auto &map = surface->m_snapshot->m_symmetry;
    const auto projected = samples.project(samples.m_origin + at::randn_like(samples.m_origin) * .03);
    if (!map.m_relation_count || !at::allclose(samples.project(projected), projected, 1e-10, 1e-10))
    {
        throw std::runtime_error("Invalid rotational projection");
    }
    const auto values = projected.accessor<double, 2>();
    for (size_t i = 0; i < map.m_relation_count; ++i)
    {
        const auto *relation = map.m_relations + 3 * i;
        const auto source = relation[0], image = relation[1];
        const auto *matrix = map.m_transforms + 12 * relation[2];
        for (int axis = 0; axis < 3; ++axis)
        {
            double value = matrix[4 * axis + 3];
            for (int k = 0; k < 3; ++k)
            {
                value += matrix[4 * axis + k] * values[source][k];
            }
            if (std::abs(values[image][axis] - value) > 1e-9)
            {
                throw std::runtime_error("Rotated controls lost their symmetry");
            }
        }
    }
    return 0;
}
