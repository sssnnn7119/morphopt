#include "shapeopt/objectivefuncs/boundarys.h"

#include "shapeopt/surfaces/grouped_basis.h"

namespace morphopt
{
    Tensor MinRadius::operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe, bool p_measure)
    {
        auto cost = at::zeros({}, p_values.m_positions.front().options());
        const double width = 0.05 * (1 + p_tolerance);
        for (std::size_t i = 0; i < p_values.m_positions.size(); ++i)
        {
            const auto &block = p_values.m_blocks[i];
            if (!block.m_active)
            {
                continue;
            }
            const auto radial = p_values.m_positions[i].narrow(1, 0, 2).norm(2, 1);
            auto [active, value] = m_barrier.penalty((m_radius - radial) / width, p_probe, p_measure);
            cost = cost + (block.m_area.index_select(0, active) * value).sum();
        }
        return cost;
    }

    Tensor Cylinder::operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe, bool p_measure)
    {
        auto cost = at::zeros({}, p_values.m_positions.front().options());
        const double width = 0.05 * (1 + p_tolerance);
        auto integrate = [&](const Tensor &z, const Tensor &weight)
        {
            auto [active, value] = m_barrier.penalty(z / width, p_probe, p_measure);
            return (weight.index_select(0, active) * value).sum();
        };
        for (std::size_t i = 0; i < p_values.m_positions.size(); ++i)
        {
            const auto &block = p_values.m_blocks[i];
            if (!block.m_active)
            {
                continue;
            }
            const auto &r = p_values.m_positions[i];
            const auto radial = r.narrow(1, 0, 2).norm(2, 1);
            const auto z = r.select(1, 2);
            cost = cost + integrate(radial - m_radius, block.m_area);
            cost = cost + integrate(m_bottom - z, block.m_area);
            cost = cost + integrate(z - m_height, block.m_area);
        }
        return cost;
    }
}
