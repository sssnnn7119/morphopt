#include "codesign/constraints.h"

#include "codesign/offset_boundary_part.h"
#include "shapeopt/objectivefuncs/distancesurface.h"
#include "shapeopt/surfaces/shape_samples.h"
#include "utils/validation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace morphopt
{
    namespace
    {
        constexpr double tolerance = 1e-12;
    }

    OffsetConstraint::OffsetConstraint(std::string p_name, double p_threshold) : m_barrier_thre_ratio(p_threshold)
    {
        this->m_barrier.m_name = std::move(p_name);
    }

    void OffsetConstraint::initialize(const std::vector<ShapeSamples> &p_blocks, const BoundaryPart &p_part)
    {
        const auto *shell = dynamic_cast<const OffsetBoundaryPart *>(&p_part);
        detail::require(shell, this->m_barrier.m_name + " requires an OffsetBoundaryPart");
        detail::require(this->m_p > 0 && this->m_barrier_ratio < 1., "Invalid shell barrier");
        this->m_shell_thickness = shell->m_shell_thickness;
        this->m_selected.clear();
        if (this->m_surface_ids)
        {
            for (auto index : *this->m_surface_ids)
            {
                if (index >= 0 && static_cast<std::size_t>(index) < p_blocks.size())
                {
                    this->m_selected.push_back(index);
                }
            }
        }
        else
        {
            for (std::size_t i = std::max(this->m_surface_start, 0); i < p_blocks.size(); ++i)
            {
                this->m_selected.push_back(i);
            }
        }
    }

    Tensor OffsetConstraint::integrate(const Tensor &p_violation, double p_threshold, const Tensor &p_weights,
                                       double p_tolerance, bool p_probe, bool p_measure)
    {
        const auto relative = p_violation / p_threshold;
        const auto z = (relative - this->m_barrier_ratio) / (1. - this->m_barrier_ratio + p_tolerance);
        const auto [active, penalty] = this->m_barrier.penalty(z, p_probe, p_measure, this->m_p);
        const auto exponent = this->m_hard_violation_beta * (relative.index_select(0, active).clamp_min(0) - 1.);
        const auto boost = exponent.clamp(0., 20.).exp();
        return (p_weights.index_select(0, active) * this->m_penalty_scale * penalty * boost).sum();
    }

    InwardCurvatureRadius::InwardCurvatureRadius() : OffsetConstraint("InwardCurvatureRadius", .1)
    {
    }

    Tensor InwardCurvatureRadius::operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe,
                                             bool p_measure)
    {
        auto loss = p_values.m_controls.front().sum() * 0.;
        const auto margin = std::max(this->m_shell_thickness * this->m_margin_ratio + this->m_margin, tolerance);
        const auto limit = 1. / (this->m_shell_thickness + margin);
        const auto threshold = std::max(limit * this->m_barrier_thre_ratio, tolerance);
        for (auto i : this->m_selected)
        {
            const auto &block = p_values.m_blocks[i];
            if (!block.m_derivatives)
            {
                continue;
            }
            const auto d = block.m_derivatives(p_values.m_controls[i]).unbind(1);
            const auto u = i ? d[0] : -d[0];
            const auto &v = d[1];
            const auto uv = i ? d[3] : -d[3];
            const auto cross = at::linalg_cross(v, u, 1);
            const auto unit = cross / (cross.norm(2, 1, true) + tolerance);
            const auto e = u.square().sum(1) + tolerance;
            const auto f = (u * v).sum(1);
            const auto g = v.square().sum(1) + tolerance;
            const auto l = (d[2] * unit).sum(1);
            const auto m = (uv * unit).sum(1);
            const auto n = (d[4] * unit).sum(1);
            // Trace and determinant of the shape operator from the symmetric fundamental forms.
            const auto inv_det = (e * g - f.square()).reciprocal();
            const auto trace = (g * l + e * n - 2 * f * m) * inv_det;
            const auto determinant = (l * n - m.square()) * inv_det;
            const auto gap = (trace.square() - 4. * determinant).clamp_min(0.);
            const auto root = gap / gap.clamp_min(std::numeric_limits<double>::epsilon()).sqrt();
            const auto inward = (.5 * (this->m_normal_sign * trace + std::abs(this->m_normal_sign) * root)).relu();
            loss =
                loss + this->integrate(inward - limit, threshold, block.m_quadrature, p_tolerance, p_probe, p_measure);
        }
        return loss;
    }

    OffsetSurfaceMinThickness::OffsetSurfaceMinThickness() : OffsetConstraint("OffsetSurfaceMinThickness", .05)
    {
    }

    void OffsetSurfaceMinThickness::initialize(const std::vector<ShapeSamples> &p_blocks, const BoundaryPart &p_part)
    {
        OffsetConstraint::initialize(p_blocks, p_part);
        detail::require(this->m_normal_min < this->m_normal_max, "Invalid shell normal transition");
        this->clear();
        this->m_distance = std::max(this->m_min_distance.value_or(2. * this->m_shell_thickness), tolerance);
        const auto radius = this->m_distance * std::max(1., this->m_search_ratio);
        for (auto i : this->m_selected)
        {
            const auto &block = p_blocks[i];
            const auto [surface, normals] = block.geometry(block.m_origin, i != 0);
            const auto points = surface + this->m_normal_sign * this->m_shell_thickness * normals;
            const auto host = normals.cpu().contiguous();
            const auto n = host.accessor<double, 2>();
            std::vector<int64_t> first, second;
            std::vector<double> targets;
            Distance::for_each_pair(
                points, radius,
                [&](int64_t p_a, int64_t p_b, double)
                {
                    const double opposition =
                        std::max(0., -std::inner_product(n[p_a].data(), n[p_a].data() + 3, n[p_b].data(), 0.));
                    if (opposition > this->m_normal_opposition_thre)
                    {
                        first.push_back(p_a);
                        second.push_back(p_b);
                        targets.push_back(this->m_distance * opposition);
                    }
                });
            if (!first.empty())
            {
                const auto device = points.device();
                this->m_pairs.push_back({i, at::tensor(first, at::kLong).to(device),
                                         at::tensor(second, at::kLong).to(device),
                                         at::tensor(targets, at::kDouble).to(device)});
            }
        }
    }

    Tensor OffsetSurfaceMinThickness::operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe,
                                                 bool p_measure)
    {
        auto loss = p_values.m_controls.front().sum() * 0.;
        const auto threshold = std::max(this->m_distance * this->m_barrier_thre_ratio, tolerance);
        for (const auto &[i, first, second, required] : this->m_pairs)
        {
            const auto &normal = p_values.m_normals[i];
            const auto dot = (normal.index_select(0, first) * normal.index_select(0, second)).sum(1);
            const auto facing = at::nonzero(dot < this->m_normal_max).flatten();
            const auto a = first.index_select(0, facing);
            const auto b = second.index_select(0, facing);
            const auto offset = p_values.m_positions[i] + this->m_normal_sign * this->m_shell_thickness * normal;
            const auto delta = offset.index_select(0, a) - offset.index_select(0, b);
            const auto distance = (delta.square().sum(1) + 1e-18).sqrt();
            const auto violation = required.index_select(0, facing) - distance + threshold;
            const auto t =
                (this->m_normal_max - dot.index_select(0, facing).clamp(this->m_normal_min, this->m_normal_max)) /
                (this->m_normal_max - this->m_normal_min);
            const auto angle = (6. * t.square() - 15. * t + 10.) * t.pow(3);
            const auto &area = p_values.m_blocks[i].m_area;
            const auto weights = angle * area.index_select(0, a) * area.index_select(0, b);
            loss = loss + this->integrate(violation, threshold, weights, p_tolerance, p_probe, p_measure);
        }
        return loss;
    }
}
