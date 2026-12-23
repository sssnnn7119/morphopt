#include "shapeopt/surfaces/bsp_surface.h"

#include "shapeopt/mesh_io.h"
#include "utils/bsp_basis.h"
#include "utils/validation.h"

#include <ATen/ATen.h>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <span>

namespace morphopt
{
    namespace
    {
        using UV = std::array<double, 2>;
        using Basis = ControlPointSurface::Basis;

        /// Local tensor-product basis, shared by FE projection and regular shape samples.
        struct Patch
        {
            const BspSurface &m_surface;
            BspBasis m_u, m_v;

            void evaluate(const UV &p_uv)
            {
                m_u.evaluate(p_uv[0], 0., 1., m_surface.m_rows, m_surface.m_degree);
                m_v.evaluate(p_uv[1], 0., 1., m_surface.m_columns, m_surface.m_degree, true);
            }

            /// Visit each control exactly once, in value, u, v, uu, uv, vv derivative order.
            template <class F> void visit(F p_apply) const
            {
                const auto width = m_surface.m_degree + 1;
                const auto columns = m_surface.m_columns;
                for (int i = 0; i < width; ++i)
                {
                    for (int j = 0; j < width; ++j)
                    {
                        const auto index = (m_u.m_first + i) * columns + (m_v.m_first + j) % columns;
                        p_apply(i * width + j, index,
                                std::array{m_u.m_values[i] * m_v.m_values[j], m_u.m_slopes[i] * m_v.m_values[j],
                                           m_u.m_values[i] * m_v.m_slopes[j], m_u.m_curvatures[i] * m_v.m_values[j],
                                           m_u.m_slopes[i] * m_v.m_slopes[j], m_u.m_values[i] * m_v.m_curvatures[j]});
                    }
                }
            }

            /// Evaluate the position alone for the seed grid and line search, or the full Newton jet.
            template <int N> std::array<Point, N> map(const UV &p_uv)
            {
                evaluate(p_uv);
                std::array<Point, N> fields{};
                const auto controls = m_surface.m_controls.accessor<double, 2>();
                visit(
                    [&](int, int64_t index, const auto &w)
                    {
                        for (int k = 0; k < N; ++k)
                        {
                            for (int axis = 0; axis < 3; ++axis)
                            {
                                fields[k][axis] += w[k] * controls[index][axis];
                            }
                        }
                    });
                return fields;
            }
        };

        /// Freeze basis coefficients at matched FE sites or at the regular integration grid.
        template <class Sites>
        Basis stencils(const BspSurface &p_surface, int64_t p_count, int p_components, Sites p_site)
        {
            const int width = p_surface.m_degree + 1;
            Basis result{at::empty({width * width, p_count}, at::kLong),
                         at::empty({p_components, width * width, p_count}, at::kDouble)};
            auto ids = result.m_indices.accessor<int64_t, 2>();
            auto weights = result.m_weights.accessor<double, 3>();
            Patch patch{p_surface};
            for (int64_t i = 0; i < p_count; ++i)
            {
                patch.evaluate(p_site(i));
                patch.visit(
                    [&](int k, int64_t index, const auto &w)
                    {
                        ids[k][i] = index;
                        for (int d = 0; d < p_components; ++d)
                        {
                            weights[d][k][i] = w[d];
                        }
                    });
            }
            return result;
        }

        double dot(const Point &p_a, const Point &p_b)
        {
            return std::inner_product(p_a.begin(), p_a.end(), p_b.begin(), 0.);
        }

        Point difference(const Point &p_a, const Point &p_b)
        {
            return {p_a[0] - p_b[0], p_a[1] - p_b[1], p_a[2] - p_b[2]};
        }

        /// Minimize squared Cartesian distance using the Python BSP projection's batch stopping
        /// rule. Accept each node's first improving step, halving at most seven times.
        void refine(Patch &p_patch, std::span<const int64_t> p_rows, std::span<UV> p_uv)
        {
            struct Step
            {
                double du, dv, error2;
            };
            std::vector<Step> steps(p_rows.size());
            for (int iteration = 0; iteration < 10; ++iteration)
            {
                bool converged = true;
                for (size_t i = 0; i < p_rows.size(); ++i)
                {
                    const auto &point = p_patch.m_surface.m_nodes[p_rows[i]];
                    const auto [r, ru, rv, ruu, ruv, rvv] = p_patch.map<6>(p_uv[i]);
                    const auto diff = difference(r, point);
                    const auto gu = dot(diff, ru), gv = dot(diff, rv);
                    converged &= std::sqrt(gu * gu + gv * gv) < .01;
                    const auto a = dot(ru, ru) + dot(diff, ruu);
                    const auto b = dot(ru, rv) + dot(diff, ruv);
                    const auto c = dot(rv, rv) + dot(diff, rvv);
                    const auto det = a * c - b * b;
                    const auto denom = std::abs(det) < 1e-12 ? 1e-12 : det;
                    steps[i] = {(b * gv - c * gu) / denom, (b * gu - a * gv) / denom, dot(diff, diff)};
                }
                if (converged)
                {
                    break;
                }
                for (size_t i = 0; i < p_rows.size(); ++i)
                {
                    const auto &point = p_patch.m_surface.m_nodes[p_rows[i]];
                    const auto [du, dv, error2] = steps[i];
                    for (double alpha = 1.; alpha >= 1. / 128.; alpha *= .5)
                    {
                        const UV trial{std::clamp(p_uv[i][0] + alpha * du, 0., 1.),
                                       std::clamp(p_uv[i][1] + alpha * dv, 0., 1.)};
                        const auto error = difference(p_patch.map<1>(trial)[0], point);
                        if (dot(error, error) < error2)
                        {
                            p_uv[i] = trial;
                            break;
                        }
                    }
                }
            }
        }
    }

    std::tuple<at::Tensor, at::Tensor> BspSurface::basis(int p_rows, int p_columns) const
    {
        detail::require(p_rows > 1 && p_columns > 0 && m_rows > m_degree && m_columns > m_degree,
                        "Invalid B-spline sampling grid");
        const auto grid = [=](int64_t i)
        { return UV{double(i / p_columns) / (p_rows - 1), double(i % p_columns + 1) / p_columns}; };
        auto result = stencils(*this, int64_t(p_rows) * p_columns, 6, grid);
        return {std::move(result.m_indices), std::move(result.m_weights)};
    }

    void BspSurface::match_coordinates()
    {
        const auto z = m_controls.select(1, 2);
        const double bottom = z.min().item<double>(), head = z.max().item<double>();
        std::vector<int64_t> side;
        for (size_t i = 0; i < m_nodes.size(); ++i)
        {
            if (m_nodes[i][2] > bottom + 1e-5 && m_nodes[i][2] < head - 1e-5)
            {
                side.push_back(i);
            }
        }
        m_side_ids = at::tensor(side, at::kLong);

        // The axial grid includes both ends. The periodic grid omits the duplicate seam at v=1.
        const int rows = 5 * m_rows, columns = 5 * (m_columns + 1) - 1;
        const auto seed = [=](int64_t i)
        { return UV{double(i / columns) / (rows - 1), double(i % columns) / columns}; };
        Patch patch{*this};
        std::vector<Point> points(int64_t(rows) * columns);
        for (size_t i = 0; i < points.size(); ++i)
        {
            points[i] = patch.map<1>(seed(i))[0];
        }
        const detail::PointLocator tree(points.front().data(), points.size());
        std::vector<UV> uv(side.size());
        for (size_t i = 0; i < side.size(); ++i)
        {
            uv[i] = seed(tree.nearest(m_nodes[side[i]].data()));
        }
        constexpr size_t batch = 40960;
        for (size_t start = 0; start < side.size(); start += batch)
        {
            const auto count = std::min(batch, side.size() - start);
            refine(patch, std::span(side).subspan(start, count), std::span(uv).subspan(start, count));
        }
        m_side_basis = stencils(*this, side.size(), 3, [&](int64_t i) { return uv[i]; });

        // End-set selection has its own tolerance and uses projected node heights, as in get_node_sets.
        const auto positions = map_design_nodes(m_controls).select(1, 2);
        const auto low = positions.min().item<double>(), high = positions.max().item<double>();
        const auto height = positions.accessor<double, 1>();
        m_caps = {};
        for (int64_t i = 0; i < positions.size(0); ++i)
        {
            if (std::abs(height[i] - low) < .001)
            {
                m_caps[0].push_back(i);
            }
            if (std::abs(height[i] - high) < .001)
            {
                m_caps[1].push_back(i);
            }
        }
    }
}
