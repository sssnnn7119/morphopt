#include "shapeopt/surfaces/bsp_surface.h"

#include "shapeopt/surfaces/bsp_basis.h"

#include <ATen/ATen.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace morphopt
{
    void BspBasis::evaluate(double p_coordinate, double p_low, double p_high, int64_t p_count, int p_degree,
                            bool p_periodic)
    {
        if (!(p_coordinate >= p_low && p_coordinate <= p_high))
        {
            throw std::invalid_argument("Sample outside B-spline domain");
        }
        const auto spans = p_periodic ? p_count : p_count - p_degree;
        const double scale = static_cast<double>(spans) / (p_high - p_low);
        const double u = (p_coordinate - p_low) * scale;
        this->m_first = std::min(static_cast<int64_t>(u), spans - 1);
        this->m_values.resize(p_degree + 1);
        this->m_slopes.resize(p_degree + 1);
        this->m_curvatures.resize(p_degree + 1);
        this->m_values[0] = 1;
        this->m_slopes[0] = 0;

        // Each lower-degree function contributes to two neighbors. Integer knots avoid subtracting
        // nearly equal normalized parameters when many spans cover a small domain.
        for (int degree = 1; degree <= p_degree; ++degree)
        {
            double next = 0, slope = 0, curvature = 0;
            for (int j = 0; j < degree; ++j)
            {
                const auto knot = this->m_first + j + 1;
                const auto right = p_periodic ? knot : std::min(spans, knot);
                const auto left = p_periodic ? knot - degree : std::max<int64_t>(0, knot - degree);
                const double factor = this->m_values[j] / (right - left);
                const double first = degree * scale * factor;
                const double second = degree * scale * this->m_slopes[j] / (right - left);
                this->m_values[j] = next + (right - u) * factor;
                this->m_slopes[j] = slope - first;
                this->m_curvatures[j] = curvature - second;
                next = (u - left) * factor;
                slope = first;
                curvature = second;
            }
            this->m_values[degree] = next;
            this->m_slopes[degree] = slope;
            this->m_curvatures[degree] = curvature;
        }
    }

    void BspSurface::initialize_cylinder(double p_r0, double p_length, double p_seed_size, int p_num_u_ratio,
                                         int p_num_v_ratio, int p_degree, std::array<double, 3> p_init_location,
                                         double p_perturbation_l)
    {
        detail::require(p_r0 > 0 && p_length > 0 && p_seed_size > 0 && p_num_u_ratio > 0 && p_num_v_ratio > 0 &&
                            p_degree > 0,
                        "Invalid B-spline cylinder dimensions");
        constexpr double tau = 2 * std::numbers::pi;
        // Python rounds half-integers to even when aligning the control counts.
        const auto rounded = [](double value) { return static_cast<int>(std::nearbyint(value)); };
        const auto circumferential = rounded(tau * p_r0 / p_seed_size);
        const int segment = std::lcm(12, p_num_u_ratio);
        this->m_columns = std::max(1, rounded(double(circumferential) / segment)) * segment;
        this->m_rows = rounded(p_length / p_seed_size);
        if (p_num_v_ratio > 1)
        {
            const int reserved = 2 * m_guard + p_degree;
            const int unit = std::lcm(2, p_num_v_ratio);
            const int minimum = (p_num_v_ratio * (p_degree + 1) + unit - 1) / unit;
            this->m_rows = reserved + unit * std::max(minimum, rounded(double(this->m_rows - reserved) / unit));
        }
        else if (this->m_rows % 2 == 0)
        {
            ++this->m_rows;
        }
        detail::require(this->m_rows > p_degree && this->m_columns > p_degree,
                        "Too few cylinder controls for the requested B-spline degree");
        this->m_init_size = p_seed_size;
        this->m_degree = p_degree;
        this->m_controls = at::empty({int64_t(this->m_rows) * this->m_columns, 3}, at::kDouble);
        auto points = this->m_controls.accessor<double, 2>();
        for (int i = 0; i < this->m_rows; ++i)
        {
            const auto z = p_length * i / (this->m_rows - 1);
            const auto r = p_perturbation_l > 0 ? p_r0 * (1 + .04 * std::cos(tau * z / p_perturbation_l)) : p_r0;
            for (int j = 0; j < this->m_columns; ++j)
            {
                const auto angle = tau * (this->m_columns - 1 - j) / this->m_columns;
                auto point = points[i * this->m_columns + j];
                point[0] = p_init_location[0] + r * std::cos(angle);
                point[1] = p_init_location[1] + r * std::sin(angle);
                point[2] = p_init_location[2] + z;
            }
        }
    }

    std::pair<at::Tensor, at::Tensor> BspSurface::basis(int p_rows, int p_columns) const
    {
        detail::require(p_rows > 1 && p_columns > 0 && this->m_rows > this->m_degree &&
                            this->m_columns > this->m_degree,
                        "Invalid B-spline sampling grid");
        const int64_t count = int64_t(p_rows) * p_columns;
        const int64_t side = this->m_degree + 1, support = side * side;
        auto indices = at::empty({support, count}, at::kLong);
        auto weights = at::empty({6, support, count}, at::kDouble);
        auto ids = indices.accessor<int64_t, 2>();
        auto values = weights.accessor<double, 3>();
        std::vector<BspBasis> angular(p_columns);
        for (int j = 0; j < p_columns; ++j)
        {
            angular[j].evaluate(double(j + 1) / p_columns, 0, 1, this->m_columns, this->m_degree, true);
        }
        BspBasis u;
        for (int i = 0; i < p_rows; ++i)
        {
            u.evaluate(double(i) / (p_rows - 1), 0, 1, this->m_rows, this->m_degree);
            for (int j = 0; j < p_columns; ++j)
            {
                const auto &v = angular[j];
                const auto sample = int64_t(i) * p_columns + j;
                for (int a = 0; a < side; ++a)
                {
                    for (int b = 0; b < side; ++b)
                    {
                        const auto k = a * side + b;
                        ids[k][sample] = (u.m_first + a) * this->m_columns + (v.m_first + b) % this->m_columns;
                        values[0][k][sample] = u.m_values[a] * v.m_values[b];
                        values[1][k][sample] = u.m_slopes[a] * v.m_values[b];
                        values[2][k][sample] = u.m_values[a] * v.m_slopes[b];
                        values[3][k][sample] = u.m_curvatures[a] * v.m_values[b];
                        values[4][k][sample] = u.m_slopes[a] * v.m_slopes[b];
                        values[5][k][sample] = u.m_values[a] * v.m_curvatures[b];
                    }
                }
            }
        }
        return {std::move(indices), std::move(weights)};
    }
}
