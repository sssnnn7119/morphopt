#include "shapeopt/barriers.h"

#include "optcore/task.h"

#include <ATen/ATen.h>

namespace morphopt
{
    using at::Tensor;

    std::pair<Tensor, Tensor> Barrier::penalty(const Tensor &p_z, bool p_probe, bool p_measure)
    {
        if (p_measure && p_z.numel())
        {
            double peak = p_z.max().item<double>();
            detail::require(p_z.isfinite().all().item<bool>(), "Nonfinite " + this->m_name + " violation");
            this->m_peak = std::max(this->m_peak, peak);
        }
        const double floor = p_probe ? std::sqrt(std::numeric_limits<double>::epsilon()) : 0.;
        auto indices = at::nonzero(p_z > floor).flatten();
        auto active = p_z.index({indices});
        auto value = active.pow(3);
        if (p_probe)
        {
            value = at::where(active < 1, 3 * active, value + 2);
        }
        if (this->m_extra > 0)
        {
            value = value + this->m_extra * (active - this->m_start).clamp_min(0).pow(3);
        }
        return {indices, value};
    }
}
