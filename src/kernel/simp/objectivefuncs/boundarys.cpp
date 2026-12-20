#include "simp/objectivefuncs/boundarys.h"
#include <ATen/ATen.h>

namespace morphopt
{
    at::Tensor MaterialBound::evaluate(const at::Tensor &p_cps) const
    {
        const auto violation = this->m_lower ? this->m_limit - p_cps : p_cps - this->m_limit;
        return (violation.clamp_min(0) / 0.05).pow(this->m_power).sum();
    }
}
