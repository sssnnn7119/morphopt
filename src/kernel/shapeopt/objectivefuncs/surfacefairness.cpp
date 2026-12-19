#include "shapeopt/objectivefuncs/surfacefairness.h"

#include "shapeopt/surfaces/grouped_basis.h"

namespace morphopt
{
    Tensor Fairness::operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe, bool p_measure)
    {
        auto cost = at::zeros({}, p_values.m_controls.front().options());
        auto integrate = [&](const Tensor &z, const Tensor &weight)
        {
            auto [active, value] = this->m_barrier.penalty(z, p_probe, p_measure);
            return (weight.index({active}) * value).sum();
        };
        for (std::size_t i = 0; i < p_values.m_controls.size(); ++i)
        {
            const auto &block = p_values.m_blocks[i];
            if (!block.m_derivatives)
            {
                continue;
            }
            auto d = (*block.m_derivatives)(p_values.m_controls[i]).unbind(1);
            const auto u = i ? d[0] : -d[0];
            const auto &v = d[1];
            const auto uv = i ? d[3] : -d[3];
            // The two fundamental forms are symmetric. Evaluate their three
            // independent entries directly, without batches of tiny matrix products.
            auto normal = at::linalg_cross(v, u, 1);
            auto inv_area = normal.norm(2, 1).reciprocal();
            auto unit = normal * inv_area.unsqueeze(1);
            auto e = u.square().sum(1);
            auto f = (u * v).sum(1);
            auto g = v.square().sum(1);
            auto l = (d[2] * unit).sum(1);
            auto m = (uv * unit).sum(1);
            auto b = (d[4] * unit).sum(1);
            auto inv_det = inv_area.square();
            auto curvature = ((g * l + e * b - 2 * f * m) * inv_det).square() - 2 * (l * b - m.square()) * inv_det;
            auto t = 0.5 * (e + g) * inv_area;
            auto gap = ((t - 1) * (t + 1)).clamp_min(0);
            auto stretch = t + gap / gap.clamp_min(std::numeric_limits<double>::epsilon()).sqrt();
            auto price = [&](const Tensor &values, double limit)
            { return integrate((values - limit * 0.8) / (limit * ((1. - 0.8) + p_tolerance)), block.m_quadrature); };
            cost = cost + (price(curvature, this->m_max_curvature) + price(stretch, 2.5));
        }
        return cost;
    }
}
