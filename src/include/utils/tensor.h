#pragma once

#include <ATen/core/Tensor.h>
#include <torchfea/tensor.hpp>

#include <memory>

namespace morphopt
{
    /// Share a LibTorch tensor with TorchFEA without detaching its autograd graph.
    ///
    /// @param[in] p_tensor Tensor in the LibTorch runtime shared by both libraries.
    /// @return Owned TorchFEA handle retaining the same storage and gradient history.
    [[nodiscard]] inline torchfea::api::Tensor to_torchfea(const at::Tensor &p_tensor)
    {
        auto tensor = std::make_unique<at::Tensor>(p_tensor);
        auto result = torchfea::api::Tensor::from_aten(tensor.get());
        tensor.release();
        return result;
    }

    /// Retain a TorchFEA tensor in MorphOpt while releasing the exported wrapper.
    ///
    /// @param[in] p_tensor Live TorchFEA tensor, including borrowed callback inputs.
    /// @return LibTorch tensor sharing the original storage and gradient history.
    [[nodiscard]] inline at::Tensor to_aten(const torchfea::api::Tensor &p_tensor)
    {
        const auto tensor = p_tensor.to_aten();
        return *static_cast<const at::Tensor *>(tensor.get());
    }
}
