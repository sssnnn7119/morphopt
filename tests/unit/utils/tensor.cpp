#include "utils/tensor.h"

#include <ATen/ops/tensor.h>
#include <torch/csrc/autograd/autograd.h>

#include <stdexcept>

/// Check that a CPU tensor retains its storage and gradient graph across a TorchFEA round trip.
///
/// @return Zero if the gradient reaches the original leaf after the temporary handles are released.
int main()
{
    using namespace morphopt;
    const auto input = at::tensor({-2., 3.}, at::kDouble).requires_grad_(true);
    at::Tensor result;
    {
        const auto squared = input.square();
        result = to_aten(to_torchfea(squared));
        if (!result.is_alias_of(squared))
        {
            throw std::runtime_error("TorchFEA round trip copied the tensor storage");
        }
    }
    const auto gradient = torch::autograd::grad({result.sum()}, {input}).front();
    if (!gradient.equal(at::tensor({-4., 6.}, at::kDouble)))
    {
        throw std::runtime_error("Incorrect gradient after TorchFEA round trip");
    }
}
