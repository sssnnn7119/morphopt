#include "shapeopt/surfaces/bsp_basis.h"

#include <algorithm>
#include <stdexcept>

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
}
