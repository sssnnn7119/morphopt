#include "shapeopt/objectivefuncs/surfacefairness.h"

#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/grouped_basis.h"
#include "shapeopt/surfaces/npz.h"

namespace morphopt
{
    namespace
    {
        /// Compute squared relative derivatives of the diagonal metric in Eu, Ev, Gu, Gv order.
        ///
        /// @param[in] p_d Tangents and second derivatives in u, v, uu, uv, vv order.
        /// @param[in] p_e Squared length of the u tangent.
        /// @param[in] p_g Squared length of the v tangent.
        /// @return Four dimensionless rows in parameter sample order.
        Tensor metric_variation(const std::vector<Tensor> &p_d, const Tensor &p_e, const Tensor &p_g)
        {
            const auto u = (2 / p_e).unsqueeze(1) * p_d[0];
            const auto v = (2 / p_g).unsqueeze(1) * p_d[1];
            return at::stack({(u * p_d[2]).sum(1), (u * p_d[3]).sum(1), (v * p_d[3]).sum(1), (v * p_d[4]).sum(1)})
                .square();
        }
    }

    void Fairness::initialize(const std::vector<ShapeSamples> &p_blocks, const BoundaryPart &)
    {
        this->m_compensation.resize(p_blocks.size());
        for (std::size_t i = 0; i < p_blocks.size(); ++i)
        {
            const auto &block = p_blocks[i];
            if (!block.m_bsp || !block.m_derivatives)
            {
                continue;
            }
            auto &factors = this->m_compensation[i];
            if (factors.defined())
            {
                factors = factors.to(block.m_origin);
                continue;
            }
            const auto &surface = *block.m_bsp;
            const auto initial = surface.m_initial_controls.to(block.m_origin);
            const auto derivatives = (*block.m_derivatives)(initial).unbind(1);
            const auto variation =
                metric_variation(derivatives, derivatives[0].square().sum(1), derivatives[1].square().sum(1));
            const double u = 2 * surface.m_rows * surface.m_init_size;
            const double v = 2 * surface.m_columns * surface.m_init_size;
            const auto lengths = at::tensor({u * u, v * v, u * u, v * v}, at::kDouble).to(initial).unsqueeze(1);
            // Clamped ends can already exceed the unit limit. Freeze those samples at the activation threshold.
            factors = at::where(variation > lengths, variation / .8, lengths).reciprocal().detach();
        }
    }

    void Fairness::save(const std::filesystem::path &p_folder) const
    {
        const auto path = p_folder / "initial_compensation.npz";
        if (std::filesystem::exists(path))
        {
            return;
        }
        Arrays arrays;
        for (std::size_t i = 0; i < this->m_compensation.size(); ++i)
        {
            if (this->m_compensation[i].defined())
            {
                arrays.emplace(std::to_string(i), this->m_compensation[i]);
            }
        }
        if (!arrays.empty())
        {
            std::filesystem::create_directories(p_folder);
            save_npz(path, arrays);
        }
    }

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
            if (block.m_bsp)
            {
                const auto variation = metric_variation(d, e, g) * this->m_compensation.at(i);
                const auto nonorthogonality = f.square() / (e * g);
                // One active set covers all six measures and reuses the same quadrature weights.
                const auto scaled =
                    at::cat({curvature / this->m_max_curvature, nonorthogonality / .2, variation.flatten()});
                auto [active, value] = this->m_barrier.penalty((scaled - .8) / (.2 + p_tolerance), p_probe, p_measure);
                const auto weights = block.m_quadrature.index_select(0, active.remainder(curvature.numel()));
                cost = cost + (weights * value).sum();
                continue;
            }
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
