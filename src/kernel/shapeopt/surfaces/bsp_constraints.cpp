#include "shapeopt/surfaces/bsp_surface.h"

#include <ATen/ATen.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace morphopt
{
    void BspSurface::add_constraint(BspConstraint p_constraint)
    {
        std::visit(
            [this]<typename Constraint>(const Constraint &constraint)
            {
                if constexpr (std::is_same_v<Constraint, BspMirrorConstraint>)
                {
                    detail::require((constraint.m_plane == "xz" && constraint.m_offset == 0.) ||
                                        constraint.m_plane == "xy",
                                    "BSP mirror plane must be y=0 or z=offset");
                }
                else if constexpr (std::is_same_v<Constraint, BspZPeriodicityConstraint>)
                {
                    const auto intervals = this->m_rows - 2 * m_guard - this->m_degree;
                    detail::require(constraint.m_periods >= 2 && intervals % constraint.m_periods == 0 &&
                                        intervals / constraint.m_periods > this->m_degree,
                                    "Axial control count is incompatible with BSP periodicity");
                }
                else if constexpr (std::is_same_v<Constraint, BspRotationalSymmetryConstraint>)
                {
                    detail::require(constraint.m_order >= 2 && this->m_columns % constraint.m_order == 0,
                                    "BSP rotational order must divide the circumferential control count");
                }
            },
            p_constraint);
        this->m_constraints.push_back(std::move(p_constraint));
    }

    at::Tensor BspSurface::project(const at::Tensor &p_controls, const at::Tensor &p_reference) const
    {
        const auto reference = (p_reference.defined() ? p_reference : this->m_controls.to(p_controls))
                                   .view({this->m_rows, this->m_columns, 3});
        auto points = p_controls.reshape_as(reference).clone();
        const auto fix_ends = [&]()
        {
            points[0].copy_(reference[0]);
            points[-1].copy_(reference[-1]);
            const auto guard = std::min(m_guard, this->m_rows);
            const auto z = points.select(2, 2);
            const auto z0 = reference.select(2, 2);
            z.slice(0, 0, guard).copy_(z0.slice(0, 0, guard));
            z.slice(0, -guard).copy_(z0.slice(0, -guard));
        };
        fix_ends();
        for (const auto &constraint : this->m_constraints)
        {
            points = std::visit(
                [&]<typename Constraint>(const Constraint &term) -> at::Tensor
                {
                    if constexpr (std::is_same_v<Constraint, BspZPeriodicityConstraint>)
                    {
                        const int intervals = this->m_rows - 2 * m_guard - this->m_degree;
                        const int count = intervals / term.m_periods;
                        const auto block = points.slice(0, m_guard, m_guard + count);
                        const auto shift =
                            (reference[-1] - reference[0]).mean(0) * (double(count) / (this->m_rows - 1));
                        std::vector<at::Tensor> rows{points.slice(0, 0, m_guard), block};
                        for (int i = 1; i < term.m_periods; ++i)
                        {
                            rows.push_back(block + i * shift);
                        }
                        rows.push_back(block.slice(0, 0, this->m_degree) + term.m_periods * shift);
                        rows.push_back(points.slice(0, -m_guard));
                        return at::cat(rows);
                    }
                    else if constexpr (std::is_same_v<Constraint, BspRotationalSymmetryConstraint>)
                    {
                        const auto sector = points.slice(1, 0, this->m_columns / term.m_order);
                        const auto x = sector.select(2, 0), y = sector.select(2, 1), z = sector.select(2, 2);
                        std::vector<at::Tensor> sectors{sector};
                        for (int i = 1; i < term.m_order; ++i)
                        {
                            const auto angle = -2 * std::numbers::pi * i / term.m_order;
                            const auto c = std::cos(angle), s = std::sin(angle);
                            sectors.push_back(at::stack({c * x - s * y, s * x + c * y, z}, 2));
                        }
                        return at::cat(sectors, 1);
                    }
                    else if constexpr (std::is_same_v<Constraint, BspMirrorConstraint>)
                    {
                        const auto axis = term.m_plane == "xz" ? 1 : 2;
                        const auto reflected = points.flip({2 - axis});
                        auto projected = .5 * (points + reflected);
                        projected.select(2, axis).copy_(term.m_offset +
                                                        .5 * (points.select(2, axis) - reflected.select(2, axis)));
                        return projected;
                    }
                    else
                    {
                        const auto middle = .5 * (reference[0].select(1, 2) + reference[-1].select(1, 2)).mean();
                        if constexpr (std::is_same_v<Constraint, BspZAntisymmetryConstraint>)
                        {
                            const auto reflected = at::roll(points.flip({0, 1}), {-1}, {1});
                            const auto center = reference[0].select(1, 1).mean();
                            return at::stack({.5 * (points.select(2, 0) + reflected.select(2, 0)),
                                              center + .5 * (points.select(2, 1) - reflected.select(2, 1)),
                                              middle + .5 * (points.select(2, 2) - reflected.select(2, 2))},
                                             2);
                        }
                        const auto reflected = points.flip({0});
                        auto projected = .5 * (points + reflected);
                        projected.select(2, 2).copy_(middle + .5 * (points.select(2, 2) - reflected.select(2, 2)));
                        return projected;
                    }
                },
                constraint);
            fix_ends();
        }
        return points.reshape_as(p_controls);
    }
}
