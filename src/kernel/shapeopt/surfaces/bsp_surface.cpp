#include "shapeopt/surfaces/bsp_surface.h"

#include "shapeopt/surfaces/base_constraints.h"
#include "utils/bsp_basis.h"
#include "utils/npz.h"
#include "utils/validation.h"

#include <ATen/ATen.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>
#include <type_traits>
#include <utility>

namespace morphopt
{
    std::unique_ptr<BspSurface> BspSurface::initialize_cylinder(const std::string &p_name, bool p_updatable,
                                                                double p_r0, double p_length, double p_seed_size,
                                                                int p_num_u_ratio, int p_num_v_ratio, int p_degree,
                                                                std::array<double, 3> p_init_location,
                                                                double p_perturbation_l)
    {
        detail::require(p_r0 > 0 && p_length > 0 && p_seed_size > 0 && p_num_u_ratio > 0 && p_num_v_ratio > 0 &&
                            p_degree > 0,
                        "Invalid B-spline cylinder dimensions");
        auto surface = std::unique_ptr<BspSurface>(new BspSurface(p_name, p_updatable, p_seed_size));
        constexpr double tau = 2 * std::numbers::pi;
        // Python rounds half-integers to even when aligning the control counts.
        const auto rounded = [](double value) { return static_cast<int>(std::nearbyint(value)); };
        const auto circumferential = rounded(tau * p_r0 / p_seed_size);
        const int segment = std::lcm(12, p_num_u_ratio);
        surface->m_columns = std::max(1, rounded(double(circumferential) / segment)) * segment;
        surface->m_rows = rounded(p_length / p_seed_size);
        if (p_num_v_ratio > 1)
        {
            const int reserved = 2 * m_guard + p_degree;
            const int unit = std::lcm(2, p_num_v_ratio);
            const int minimum = (p_num_v_ratio * (p_degree + 1) + unit - 1) / unit;
            surface->m_rows = reserved + unit * std::max(minimum, rounded(double(surface->m_rows - reserved) / unit));
        }
        else if (surface->m_rows % 2 == 0)
        {
            ++surface->m_rows;
        }
        detail::require(surface->m_rows > p_degree && surface->m_columns > p_degree,
                        "Too few cylinder controls for the requested B-spline degree");
        surface->m_degree = p_degree;
        surface->m_controls = at::empty({int64_t(surface->m_rows) * surface->m_columns, 3}, at::kDouble);
        auto points = surface->m_controls.accessor<double, 2>();
        for (int i = 0; i < surface->m_rows; ++i)
        {
            const auto z = p_length * i / (surface->m_rows - 1);
            const auto r = p_perturbation_l > 0 ? p_r0 * (1 + .04 * std::cos(tau * z / p_perturbation_l)) : p_r0;
            for (int j = 0; j < surface->m_columns; ++j)
            {
                const auto angle = tau * (surface->m_columns - 1 - j) / surface->m_columns;
                auto point = points[i * surface->m_columns + j];
                point[0] = p_init_location[0] + r * std::cos(angle);
                point[1] = p_init_location[1] + r * std::sin(angle);
                point[2] = p_init_location[2] + z;
            }
        }
        return surface;
    }

    BspSurface::Caps BspSurface::cap_nodes() const
    {
        Caps caps;
        const auto &ids = this->m_volume_ids;
        detail::require(ids.size() == static_cast<std::size_t>(this->control_count() + 2),
                        "Missing volume node correspondence");
        for (std::size_t i = 0; i < caps.size(); ++i)
        {
            const auto start = i == 0 ? ids.begin() : ids.end() - 2 - this->m_columns;
            caps[i].assign(start, start + this->m_columns);
            caps[i].push_back(ids[ids.size() - 2 + i]);
        }
        return caps;
    }

    at::Tensor BspSurface::map_design_nodes(const at::Tensor &p_controls) const
    {
        const auto side = Basis{this->m_indices, this->m_weights.narrow(0, 0, 1)}(p_controls).squeeze(1);
        const auto n = this->m_columns;
        return at::cat({side, side.narrow(0, 0, n).mean(0, true), side.narrow(0, side.size(0) - n, n).mean(0, true)});
    }

    at::Tensor BspSurface::node_normals(const at::Tensor &p_controls) const
    {
        const auto field = Basis{this->m_indices, this->m_weights.narrow(0, 0, 3)}(p_controls);
        auto normals = at::cross(field.select(1, 2), field.select(1, 1), 1);
        normals = normals / normals.norm(2, 1, true);
        // A rigid follower can tilt the cylinder, so its cap normals follow the initial axis.
        const auto &initial = this->m_initial_controls;
        const auto width = this->m_columns;
        auto axis = initial.narrow(0, initial.size(0) - width, width).mean(0) - initial.narrow(0, 0, width).mean(0);
        axis = (axis / axis.norm()).to(normals.options());
        return at::cat({normals, at::stack({axis, -axis})});
    }

    void BspSurface::sample_nodes()
    {
        const auto points = this->map_design_nodes(this->m_controls).contiguous();
        this->m_nodes.resize(points.size(0));
        std::memcpy(this->m_nodes.data(), points.data_ptr<double>(), points.nbytes());
    }

    void BspSurface::reinitialize(const std::filesystem::path &p_checkpoint)
    {
        if (!this->m_indices.defined())
        {
            const int rows = this->m_rows, columns = this->m_columns;
            this->m_initial_controls = this->project(this->m_controls);
            if (p_checkpoint.empty())
            {
                this->m_controls = this->m_initial_controls;
            }
            else
            {
                const auto state = load_npz(p_checkpoint);
                const auto &controls = state.at("control_points");
                detail::require(controls.sizes() == this->m_controls.sizes() &&
                                    state.at("degree").item<int>() == this->m_degree &&
                                    state.at("size").equal(at::tensor({rows, columns}, at::kLong)),
                                "Mismatched BSP control net");
                this->m_controls = controls.to(at::kDouble);
            }
            std::tie(this->m_indices, this->m_weights) = this->basis(rows, columns);
            // Clockwise rings close without a duplicate seam. The final two vertices are cap centers.
            this->m_faces.reserve(2 * rows * columns);
            for (int j = 0; j < columns; ++j)
            {
                const int next = (j + 1) % columns;
                for (int i = 0; i < rows - 1; ++i)
                {
                    const int a = i * columns + j, b = i * columns + next;
                    this->m_faces.push_back({a, a + columns, b + columns});
                    this->m_faces.push_back({a, b + columns, b});
                }
                const int top = (rows - 1) * columns;
                this->m_faces.push_back({rows * columns, j, next});
                this->m_faces.push_back({rows * columns + 1, top + next, top + j});
            }
        }
        this->sample_nodes();
    }

    void BspSurface::follow(const ControlPointSurface &p_source, const SurfaceRelationConstraint &p_relation)
    {
        const auto &source = static_cast<const BspSurface &>(p_source);
        this->m_volume_ids.clear();
        this->m_faces = source.m_faces;
        this->m_rebuilt = source.m_rebuilt;
        this->m_rows = source.m_rows;
        this->m_columns = source.m_columns;
        this->m_degree = source.m_degree;
        this->m_init_size = source.m_init_size;
        this->m_initial_controls = p_relation.apply(source.m_initial_controls);
        this->m_controls = p_relation.apply(source.m_controls);
        this->m_indices = source.m_indices;
        this->m_weights = source.m_weights;
        this->sample_nodes();
    }

    void BspSurface::save(const std::filesystem::path &p_path) const
    {
        const auto degree = this->m_degree;
        const auto rows = this->m_rows, columns = this->m_columns;
        const auto axial = at::arange(-degree, rows + 1, at::kDouble) / (rows - degree);
        const auto angular = at::arange(-degree, columns + degree + 1, at::kDouble) / columns;
        save_npz(p_path,
                 {{"control_points", this->m_controls},
                  {"size", at::tensor({rows, columns}, at::kLong)},
                  {"degree", at::tensor({degree}, at::kLong)},
                  {"knots_0", axial.clamp(0, 1)},
                  {"knots_1", angular}},
                 {{"basis_types", {"BasisClamped", "BasisCircular"}}});
    }

    std::tuple<at::Tensor, at::Tensor> BspSurface::basis(int p_rows, int p_columns) const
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
