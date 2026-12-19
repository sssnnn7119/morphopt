#include "simp/objectivefuncs/densityfield.h"

#include <ATen/ATen.h>

namespace morphopt
{
    at::Tensor DensityFieldMinimize::evaluate(const at::Tensor &p_cps) const
    {
        return this->m_scale * (p_cps.sum() + 1).square();
    }
}
