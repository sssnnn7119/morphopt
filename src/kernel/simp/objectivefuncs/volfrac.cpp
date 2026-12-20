#include "simp/objectivefuncs/volfrac.h"

#include "utils/validation.h"

namespace morphopt
{
    VolFrac::VolFrac(double p_min, double p_max, std::string p_elementname, double p_penalty)
        : MaterialConstraint("VolFrac"), m_min(p_min), m_max(p_max), m_elementname(std::move(p_elementname)),
          m_penalty(p_penalty)
    {
        detail::require(0 <= p_min && p_min <= p_max && p_max <= 1 && p_penalty >= 0, "Invalid volume fraction bounds");
    }

    void VolFrac::initialize(const SIMP_BSPFieldMaterials &p_material, const at::Device &p_device)
    {
        detail::require(this->m_elementname == p_material.m_elementname, "Volume fraction targets a different block");
        this->m_samples = p_material.samples(p_device);
        const auto weights = this->m_samples.m_volumes.flatten();
        this->m_samples.m_volumes = weights / weights.sum();
    }

    at::Tensor VolFrac::evaluate(const at::Tensor &p_cps) const
    {
        const auto density = this->m_samples.evaluate(p_cps).sigmoid();
        const auto fraction = at::dot(density, this->m_samples.m_volumes);
        return this->m_penalty *
               ((this->m_min - fraction).clamp_min(0).square() + (fraction - this->m_max).clamp_min(0).square());
    }
}
