#include "shapeopt/surfaces/base_surface.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/custom_function.h>

namespace morphopt
{
    using at::Tensor;

    namespace
    {
        using torch::autograd::AutogradContext;
        using torch::autograd::variable_list;

        /// Fixed control-to-sample map for one range of stencil widths.
        struct BasisProduct : torch::autograd::Function<BasisProduct>
        {
            /// Evaluate all components with a single gather of the control field.
            ///
            /// @param[in,out] p_ctx Retains fixed stencils, independent of the control values.
            /// @param[in] p_controls Control coordinates (control, xyz).
            /// @param[in] p_ids Control indices (width, sample).
            /// @param[in] p_weights Fixed coefficients (component, width, sample).
            /// @return Values in (component, sample, xyz) order.
            static Tensor forward(AutogradContext *p_ctx, const Tensor &p_controls, const Tensor &p_ids,
                                  const Tensor &p_weights)
            {
                p_ctx->save_for_backward({p_ids, p_weights});
                p_ctx->saved_data["count"] = p_controls.size(0);
                auto points = p_controls.index_select(0, p_ids.flatten()).view({p_ids.size(0), p_ids.size(1), 3});
                std::vector<Tensor> values;
                for (const auto &w : p_weights.unbind(0))
                {
                    values.push_back((points * w.unsqueeze(2)).sum(0));
                }
                return at::stack(values);
            }

            /// Apply the transpose and accumulate contributions sharing a control index.
            ///
            /// @param[in] p_ctx Fixed weights and indices from forward.
            /// @param[in] p_grad Gradient in (component, sample, xyz) order.
            /// @return Control gradient and empty gradients for the fixed stencil.
            static variable_list backward(AutogradContext *p_ctx, const variable_list &p_grad)
            {
                auto saved = p_ctx->get_saved_variables();
                auto ids = saved[0];
                auto weights = saved[1];
                auto grad = p_grad[0];
                auto result = at::zeros({p_ctx->saved_data["count"].toInt(), 3}, grad.options());
                if (weights.size(0) == 5 && !at::GradMode::is_enabled())
                {
                    // For first-order fairness only, skip zero rows. A zero gradient can still
                    // have a nonzero derivative when building a higher-order graph.
                    auto active = at::nonzero(grad.ne(0).any({0, 2})).flatten();
                    if (!active.numel())
                    {
                        return {result, {}, {}};
                    }
                    ids = ids.index_select(1, active);
                    weights = weights.index_select(2, active);
                    grad = grad.index_select(1, active);
                }
                auto contributions = weights[0].unsqueeze(2) * grad[0];
                for (int64_t k = 1; k < weights.size(0); ++k)
                {
                    contributions.addcmul_(weights[k].unsqueeze(2), grad[k]);
                }
                result.index_add_(0, ids.flatten(), contributions.reshape({-1, 3}));
                return {result, {}, {}};
            }
        };
    }

    BaseSurface::BaseSurface(const std::string &p_name, bool p_updatable)
        : BaseModelComponent(p_name), m_is_updatable(p_updatable)
    {
    }

    ControlPointSurface::ControlPointSurface(const std::string &p_name, bool p_updatable, double p_size)
        : BaseSurface(p_name, p_updatable), m_init_size(p_size)
    {
    }

    Tensor ControlPointSurface::Basis::operator()(const Tensor &p_controls) const
    {
        return BasisProduct::apply(p_controls, this->m_indices, this->m_weights).transpose(0, 1);
    }
}
