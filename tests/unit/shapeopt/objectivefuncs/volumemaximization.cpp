#include "shapeopt/objectivefuncs/volumemaximization.h"
#include "shapeopt/surfaces/shape_samples.h"

#include <torch/csrc/autograd/autograd.h>

#include <stdexcept>

/// Check the orientation, selected surface, weight and scaling derivative on a translated tetrahedron.
///
/// @return Zero on success.
int main()
{
    using namespace morphopt;
    std::vector<ShapeSamples> blocks(2);
    blocks[1].m_faces = at::tensor({0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3}, at::kLong).view({4, 3});
    const auto points = at::tensor({0., 0., 0., 1., 0., 0., 0., 2., 0., 0., 0., 3.}, at::kDouble).view({4, 3});
    auto scale = at::scalar_tensor(2., at::kDouble).requires_grad_(true);
    const std::vector<at::Tensor> controls{points, points * scale + 1.};
    const GeometryValues values{blocks, controls, controls, {}};
    VolumeMaximization volume(1, 2.5);
    const auto result = volume(values, 0., false, false);
    const auto gradient = torch::autograd::grad({result}, {scale}).front();
    blocks[1].m_faces = blocks[1].m_faces.flip({1});
    if (result.item<double>() != -20. || !at::allclose(gradient, at::full_like(scale, -30.)) ||
        volume(values, .1, true, true).item<double>() != 20.)
    {
        throw std::runtime_error("Incorrect signed volume term");
    }
}
