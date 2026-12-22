#include "optcore/objectivevars/workspace.h"

#include "utils/tensor.h"
#include "utils/validation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace morphopt
{
    namespace
    {
        /// Find the Gauss-Legendre rule on [-1,1] using symmetric roots.
        ///
        /// @param[in] p_order Positive number of quadrature points.
        /// @return Ascending nodes and their positive weights.
        std::vector<std::pair<double, double>> legendre(int p_order)
        {
            std::vector<std::pair<double, double>> rule(p_order);
            for (int i = 0; i < (p_order + 1) / 2; ++i)
            {
                double x = std::cos(std::numbers::pi * (i + 0.75) / (p_order + 0.5));
                for (int iteration = 0;; ++iteration)
                {
                    detail::require(iteration < 32, "Gauss-Legendre root did not converge");
                    double previous = 1.;
                    double polynomial = x;
                    for (int k = 2; k <= p_order; ++k)
                    {
                        const double next = ((2. * k - 1) * x * polynomial - (k - 1) * previous) / k;
                        previous = polynomial;
                        polynomial = next;
                    }
                    const double derivative = p_order * (previous - x * polynomial) / (1. - x * x);
                    const double correction = polynomial / derivative;
                    if (std::abs(correction) <= 4 * std::numeric_limits<double>::epsilon())
                    {
                        const double weight = 2. / ((1. - x * x) * derivative * derivative);
                        rule[i] = {-x, weight};
                        rule[p_order - 1 - i] = {x, weight};
                        break;
                    }
                    x -= correction;
                }
            }
            return rule;
        }
    }

    Workspace::Workspace(Kind p_kind, std::string p_reference_point, std::vector<Input> p_inputs,
                         std::vector<std::string> p_steps, int p_order)
        : m_kind(p_kind), m_reference_point(std::move(p_reference_point)), m_inputs(std::move(p_inputs)),
          m_steps(std::move(p_steps))
    {
        const int dimension = p_kind == Kind::Plane ? 2 : 3;
        detail::require(this->m_inputs.size() == static_cast<std::size_t>(dimension),
                        "Workspace input count does not match its axes");
        const std::size_t order = p_order;
        const auto count = this->m_steps.size();
        detail::require(p_order > 0 &&
                            (dimension == 2 ? count == 4 * order : count % 6 == 0 && count / 6 == order * order),
                        "Workspace load case count does not match its Gauss order");
        std::array<double, 3> half{};
        for (int axis = 0; axis < dimension; ++axis)
        {
            const auto &input = this->m_inputs[axis];
            detail::require(!input.m_parameters.empty() && std::isfinite(input.m_upper) && input.m_upper > 0.,
                            "Invalid workspace input");
            half[axis] = input.m_upper / 2.;
        }
        // Case order follows the original task generator: axis, side, then Cartesian product of the free axes.
        const auto rule = legendre(p_order);
        this->m_samples.reserve(count);
        for (int axis = 0; axis < dimension; ++axis)
        {
            const int a = (axis + 1) % dimension;
            const int b = dimension == 3 ? (axis + 2) % 3 : -1;
            for (int side = 0; side < 2; ++side)
            {
                const double normal = side ? 1. : -1.;
                for (const auto &[x, wx] : rule)
                {
                    Sample sample{{}, normal * half[a] * wx, a, b};
                    sample.m_point[axis] = side * this->m_inputs[axis].m_upper;
                    sample.m_point[a] = half[a] + half[a] * x;
                    if (dimension == 2)
                    {
                        if (axis == 1)
                        {
                            sample.m_weight *= -1.;
                        }
                        this->m_samples.push_back(sample);
                        continue;
                    }
                    for (const auto &[y, wy] : rule)
                    {
                        sample.m_point[b] = half[b] + half[b] * y;
                        sample.m_weight = normal * half[a] * half[b] * wx * wy;
                        this->m_samples.push_back(sample);
                    }
                }
            }
        }
    }

    at::Tensor Workspace::measure(const at::Tensor &p_motion, const at::Tensor &p_jacobian) const
    {
        const auto dimension = static_cast<int64_t>(this->m_inputs.size());
        const auto count = static_cast<int64_t>(this->m_samples.size());
        detail::require(p_motion.sizes() == at::IntArrayRef{count, dimension} &&
                            p_jacobian.sizes() == at::IntArrayRef{count, dimension, dimension},
                        "Unexpected workspace response dimensions");
        std::vector<double> weights;
        std::vector<int64_t> first;
        std::vector<int64_t> second;
        for (const auto &sample : this->m_samples)
        {
            weights.push_back(sample.m_weight);
            first.push_back(sample.m_first);
            second.push_back(sample.m_second);
        }
        auto tangents = [&](const std::vector<int64_t> &p_columns)
        {
            auto indices = at::tensor(p_columns, at::kLong).to(p_jacobian.device()).view({count, 1, 1});
            return p_jacobian.gather(2, indices.expand({count, dimension, 1})).squeeze(2);
        };
        const auto a = tangents(first);
        at::Tensor integrand;
        double divisor;
        if (dimension == 2)
        {
            integrand = p_motion.select(1, 0) * a.select(1, 1) - p_motion.select(1, 1) * a.select(1, 0);
            divisor = 2.;
        }
        else
        {
            auto flux = p_motion;
            divisor = 3.;
            if (this->m_kind == Kind::Rotation)
            {
                // Component i uses r_i - r_i^3/36 - r_i*(r_j^2+r_k^2)/12.
                const auto square = p_motion.square();
                flux = p_motion - p_motion * square / 36. - p_motion * (square.sum(1, true) - square) / 12.;
                divisor = 24.;
            }
            integrand = (flux * at::cross(a, tangents(second), 1)).sum(1);
        }
        return (integrand * at::tensor(weights, p_motion.options())).sum().abs() / divisor;
    }

    at::Tensor Workspace::evaluate(const States &p_states, const DesignVariables &) const
    {
        return m_coefficient * (*this)(p_states) / m_normalization;
    }

    at::Tensor Workspace::operator()(const States &p_states) const
    {
        std::vector<int64_t> axes;
        switch (this->m_kind)
        {
        case Kind::Plane:
            axes = {0, 2};
            break;
        case Kind::Space:
            axes = {0, 1, 2};
            break;
        case Kind::Rotation:
            axes = {3, 4, 5};
            break;
        case Kind::Pose:
            axes = {0, 2, 4};
            break;
        }
        // All equilibria use the same reduced coordinate layout. Fixed rows have zero load derivative.
        const auto &layout = p_states.at(this->m_steps.front()).apply();
        const auto begin = layout.get_rgc_slice(this->m_reference_point).first;
        const auto free = layout.get_free_rgc_indices().copy_indices_to_cpu();
        std::vector<int64_t> rows;
        std::vector<int64_t> outputs;
        for (std::size_t i = 0; i < axes.size(); ++i)
        {
            axes[i] += begin;
            const auto it = std::ranges::lower_bound(free, axes[i]);
            if (it != free.end() && *it == axes[i])
            {
                rows.push_back(it - free.begin());
                outputs.push_back(i);
            }
        }
        const auto components = at::tensor(axes, at::kLong);
        const auto indices = at::tensor(rows, at::kLong);
        const auto active = at::tensor(outputs, at::kLong);
        std::vector<at::Tensor> motion;
        std::vector<at::Tensor> matrices;
        for (const auto &step : this->m_steps)
        {
            const auto &state = p_states.at(step);
            const auto &assembly = state.apply();
            motion.push_back(to_aten(assembly.gc_to_rgc(state.get_gc())).index_select(0, components));
            std::vector<at::Tensor> columns;
            for (const auto &input : this->m_inputs)
            {
                at::Tensor column;
                for (const auto &[load, parameter] : input.m_parameters)
                {
                    auto entry = to_aten(state.get_jacobian(load)).select(1, parameter).index_select(0, indices);
                    column = column.defined() ? column + entry : entry;
                }
                columns.push_back(std::move(column));
            }
            auto matrix = at::stack(columns, 1);
            if (rows.size() != axes.size())
            {
                const auto n = components.numel();
                matrix = matrix.new_zeros({n, n}).index_copy(0, active, matrix);
            }
            matrices.push_back(std::move(matrix));
        }
        return this->measure(at::stack(motion), at::stack(matrices));
    }
}
