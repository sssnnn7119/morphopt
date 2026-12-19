#include "shapeopt/objectivefuncs/boundarys.h"

#include "shapeopt/surfaces/grouped_basis.h"

namespace morphopt
{
    Tensor Cylinder::operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe, bool p_measure)
    {
        auto cost = at::zeros({}, p_values.m_controls.front().options());
        auto integrate = [&](const Tensor &z, const Tensor &weight)
        {
            auto [active, value] = this->m_barrier.penalty(z, p_probe, p_measure);
            return (weight.index({active}) * value).sum();
        };
        for (std::size_t i = 0; i < p_values.m_controls.size(); ++i)
        {
            const auto &r = p_values.m_positions[i];
            auto radial = (r.select(1, 0).square() + r.select(1, 1).square()).sqrt() - this->m_radius;
            auto z = r.select(1, 2);
            double width = 0.05 * (1 + p_tolerance);
            const auto &weights = p_values.m_blocks[i].m_area;
            cost = cost + integrate(radial / width, weights);
            cost = cost + integrate((this->m_bottom - z) / width, weights);
            cost = cost + integrate((z - this->m_height) / width, weights);
        }
        return cost;
    }
}
