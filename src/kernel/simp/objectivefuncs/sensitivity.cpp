#include "simp/objectivefuncs/sensitivity.h"

#include <ATen/ATen.h>

namespace morphopt
{
    void Sensitivity::initialize(const at::Tensor &p_gradient, const at::Tensor &p_cps, double p_length)
    {
        this->m_origin = p_cps;
        this->m_gradient = p_gradient;
        this->m_signed_inverse = p_length > 0 ? p_gradient.sign() / p_length : at::zeros_like(p_gradient);
    }

    at::Tensor Sensitivity::evaluate(const at::Tensor &p_cps) const
    {
        // Combine the positive and negative branches without subtracting two reciprocal terms near zero.
        const auto delta = p_cps - this->m_origin;
        return (this->m_gradient * delta / (1 - this->m_signed_inverse * delta)).sum();
    }

    void QuadraticSensitivity::initialize(const at::Tensor &p_gradient, const at::Tensor &p_cps, double)
    {
        this->m_history.observe(p_cps, p_gradient);
    }
}
