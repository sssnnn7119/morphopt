#include "shapeopt/surfaces/bsp_surface.h"

#include "shapeopt/surfaces/base_constraints.h"
#include "utils/bsp_archive.h"
#include "utils/bsp_solid.h"
#include "utils/npz.h"
#include "utils/validation.h"

#include <ATen/ATen.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <type_traits>
#include <utility>

namespace morphopt
{
    std::unique_ptr<BspSurface> BspSurface::initialize_from_file(const std::string &p_name, bool p_updatable,
                                                                 const std::filesystem::path &p_path,
                                                                 double p_seed_size)
    {
        return std::unique_ptr<BspSurface>(new BspSurface(p_name, p_updatable, p_path, p_seed_size));
    }

    BspSurface::BspSurface(const std::string &p_name, bool p_updatable, const std::filesystem::path &p_path,
                           double p_seed_size)
        : ControlPointSurface(p_name, p_updatable, p_seed_size)
    {
        detail::require(p_seed_size > 0, "BSP sampling spacing must be positive");
        const auto net = detail::read_bsp_archive(p_path);
        this->m_rows = net.m_rows;
        this->m_columns = net.m_columns;
        this->m_degree = net.m_degree;
        this->m_controls = at::tensor(net.m_controls, at::kDouble).view({-1, 3});
    }

    std::unique_ptr<BspSurface> BspSurface::initialize_cylinder(const std::string &p_name, bool p_updatable,
                                                                double p_r0, double p_length, double p_seed_size,
                                                                int p_num_u_ratio, int p_num_v_ratio, int p_degree,
                                                                std::array<double, 3> p_init_location,
                                                                double p_perturbation_l)
    {
        return std::unique_ptr<BspSurface>(new BspSurface(p_name, p_updatable, p_r0, p_length, p_seed_size,
                                                          p_num_u_ratio, p_num_v_ratio, p_degree, p_init_location,
                                                          p_perturbation_l));
    }

    BspSurface::BspSurface(const std::string &p_name, bool p_updatable, double p_r0, double p_length,
                           double p_seed_size, int p_num_u_ratio, int p_num_v_ratio, int p_degree,
                           std::array<double, 3> p_init_location, double p_perturbation_l)
        : ControlPointSurface(p_name, p_updatable, p_seed_size)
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

    void BspSurface::project_volume_nodes(at::Tensor &p_coordinates) const
    {
        p_coordinates.index_copy_(0, at::tensor(m_volume_ids, at::kLong), map_design_nodes(m_controls));
    }

    BspSurface::Caps BspSurface::cap_nodes() const
    {
        detail::require(m_volume_ids.size() == m_nodes.size(), "Missing volume node correspondence");
        Caps caps = m_caps;
        for (auto &cap : caps)
        {
            for (auto &id : cap)
            {
                id = m_volume_ids[id];
            }
            std::ranges::sort(cap);
        }
        return caps;
    }

    at::Tensor BspSurface::map_design_nodes(const at::Tensor &p_controls) const
    {
        const auto nodes =
            at::from_blob(const_cast<Point *>(m_nodes.data()), {static_cast<int64_t>(m_nodes.size()), 3}, at::kDouble);
        const Basis positions{m_side_basis.m_indices, m_side_basis.m_weights.narrow(0, 0, 1)};
        return nodes.index_copy(0, m_side_ids, positions(p_controls).squeeze(1));
    }

    at::Tensor BspSurface::node_normals(const at::Tensor &p_controls) const
    {
        const auto field = m_side_basis(p_controls);
        const auto side = at::cross(field.select(1, 2), field.select(1, 1), 1);
        // A rigid follower can tilt the cylinder, so its cap normals follow the initial axis.
        const auto &initial = m_initial_controls;
        auto axis =
            initial.narrow(0, initial.size(0) - m_columns, m_columns).mean(0) - initial.narrow(0, 0, m_columns).mean(0);
        axis = (axis / axis.norm()).to(side.options());
        auto normals = axis.expand({static_cast<int64_t>(m_nodes.size()), 3}).clone();
        normals.index_copy_(0, at::tensor(m_caps[1], at::kLong), -axis.expand({int64_t(m_caps[1].size()), 3}));
        return normals.index_copy(0, m_side_ids, side / side.norm(2, 1, true));
    }

    void BspSurface::reinitialize(const std::filesystem::path &p_checkpoint, double p_mesh_size)
    {
        if (!this->m_initial_controls.defined())
        {
            this->m_initial_controls = this->project(this->m_controls);
            if (p_checkpoint.empty())
            {
                this->m_controls = this->m_initial_controls;
            }
            else
            {
                const auto restored = initialize_from_file(m_name, m_is_updatable, p_checkpoint, m_init_size);
                detail::require(restored->m_rows == m_rows && restored->m_columns == m_columns &&
                                    restored->m_degree == m_degree,
                                "Mismatched BSP control net");
                this->m_controls = std::move(restored->m_controls);
            }
        }
        const auto controls = m_controls.contiguous();
        detail::mesh_bsp_solid({controls.const_data_ptr<double>(), static_cast<size_t>(controls.numel())}, m_rows,
                               m_columns, m_degree, p_mesh_size > 0 ? p_mesh_size : m_init_size, m_nodes, m_faces);
        match_coordinates();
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
        m_side_ids = source.m_side_ids;
        m_side_basis = source.m_side_basis;
        m_caps = source.m_caps;
        m_nodes = source.m_nodes;
        auto nodes = at::from_blob(m_nodes.data(), {static_cast<int64_t>(m_nodes.size()), 3}, at::kDouble);
        nodes.copy_(p_relation.apply(nodes));
    }

    void BspSurface::save(const std::filesystem::path &p_path) const
    {
        const auto degree = this->m_degree;
        const auto rows = this->m_rows, columns = this->m_columns;
        const auto [axial, angular] = detail::uniform_bsp_knots(rows, columns, degree);
        save_npz(p_path,
                 {{"control_points", this->m_controls},
                  {"size", at::tensor({rows, columns}, at::kLong)},
                  {"degree", at::tensor({degree}, at::kLong)},
                  {"knots_0", at::tensor(axial, at::kDouble)},
                  {"knots_1", at::tensor(angular, at::kDouble)}},
                 {{"basis_types", {"BasisClamped", "BasisCircular"}}});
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
