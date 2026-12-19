#include "shapeopt/update_boundary_part.h"

#include "shapeopt/objectivefuncs/boundarys.h"
#include "shapeopt/objectivefuncs/distancesurface.h"
#include "shapeopt/strategies.h"
#include "shapeopt/surfaces/grouped_basis.h"

#include "shapeopt/surfaces/npz.h"
#include <algorithm>
#include <numbers>
#include <set>

namespace morphopt
{
    UpdaterBoundaryPart::UpdaterBoundaryPart(const std::shared_ptr<BoundaryPart> &p_part, int p_iterations,
                                             double p_length, std::unique_ptr<UpdateStrategy> p_strategy)
        : BaseUpdater(p_part, p_iterations), m_max_step_length(p_length)
    {
        detail::require(p_iterations > 0 && p_length > 0 && p_strategy, "Invalid shape update");
        detail::require(std::ranges::any_of(p_part->m_surfaceinterfaces, &BaseSurface::m_is_updatable),
                        "No updatable surface on " + p_part->m_name);
        m_update_strategy = std::move(p_strategy);
    }

    void UpdaterBoundaryPart::add_objective(std::unique_ptr<BaseObjective> p_objective)
    {
        register_objective(m_obj_funcs, std::move(p_objective));
    }

    void UpdaterBoundaryPart::add_constraint(std::unique_ptr<BaseConstraints> p_constraint)
    {
        detail::require(p_constraint && !p_constraint->m_barrier.m_name.empty(), "Missing shape constraint");
        if (const auto *distance = dynamic_cast<const Distance *>(p_constraint.get()))
        {
            detail::require(distance->m_min_distance.size() == this->part()->m_surfaceinterfaces.size(),
                            "Invalid min_distance row count");
        }
        p_constraint->m_barrier.m_name = register_constraint(p_constraint->m_barrier.m_name);
        m_constraints_funcs.push_back(std::move(p_constraint));
    }

    void UpdaterBoundaryPart::add_symmetry(const CPGEOSymmetryConstraint &p_constraint)
    {
        const auto part = this->part();
        detail::require(p_constraint.m_surface_index < part->m_surfaceinterfaces.size(),
                        "Invalid CPGEO symmetry surface");
        auto &surface = dynamic_cast<CPGEOSurface &>(*part->m_surfaceinterfaces.at(p_constraint.m_surface_index));
        surface.m_generators.push_back(p_constraint.m_transform);
    }

    UpdaterBoundaryPart::~UpdaterBoundaryPart() = default;

    void UpdaterBoundaryPart::reinitialize(const std::string &p_device, const at::Tensor &p_gradient)
    {
        if (m_obj_funcs.empty())
        {
            throw std::invalid_argument("Missing shape objective for " + m_interface_name);
        }
        const auto part = this->part();
        this->m_iteration_total = 0;
        this->m_solve_count = 0;
        for (auto &constraint : this->m_constraints_funcs)
        {
            auto &term = constraint->m_barrier;
            term = Barrier{term.m_name};
        }
        for (auto &weight : this->m_constraint_weights)
        {
            weight.m_value = 1;
        }
        this->m_blocks.clear();
        const auto &meshes = part->m_meshes;
        at::Device device(p_device);
        const bool curvature = std::ranges::any_of(this->m_constraints_funcs, &BaseConstraints::requires_curvature);
        int64_t offset = 0;
        for (std::size_t i = 0; i < meshes.size(); ++i)
        {
            const bool active = part->m_surfaceinterfaces[i]->m_is_updatable;
            const auto n = meshes[i].control_count();
            auto field = active ? p_gradient.narrow(0, offset, n) : Tensor{};
            m_blocks.emplace_back(meshes[i], field, device, active, curvature);
            m_blocks.back().m_follower = part->m_surfaceinterfaces[i]->m_is_follower;
            if (active)
            {
                offset += n;
            }
        }
        detail::require(offset == p_gradient.size(0), "Unexpected geometry gradient size");
        for (const auto &objective : m_obj_funcs)
        {
            objective->initialize(m_blocks);
        }
        if (auto *strategy = dynamic_cast<const SensitivityShapeUpdate *>(m_update_strategy.get());
            strategy && !m_constraints_funcs.empty())
        {
            strategy->weight_samples(m_blocks);
        }
        for (const auto &constraint : this->m_constraints_funcs)
        {
            constraint->initialize(this->m_blocks, *part);
        }
    }

    std::vector<Tensor> UpdaterBoundaryPart::controls(const Tensor &p_x) const
    {
        auto r2 = p_x.square().sum(1, true);
        auto r = r2.clamp_min(1e-15).sqrt();
        auto move =
            (2 / std::numbers::pi) * at::where(r2 > 1e-15, r.atan() / r, 1 - r2 / 3) * p_x * this->m_max_step_length;
        std::vector<Tensor> result;
        long offset = 0;
        for (const auto &block : this->m_blocks)
        {
            if (!block.m_active || block.m_follower)
            {
                result.push_back(block.m_origin);
                continue;
            }
            const auto size = block.m_origin.size(0);
            auto controls = block.m_origin + move.narrow(0, offset, size);
            auto projected = block.project(controls);
            result.push_back(projected);
            offset += size;
        }
        const auto target_part = part();
        for (const auto &relation : target_part->m_relations)
        {
            relation.apply(result);
        }
        return result;
    }

    std::vector<Tensor> UpdaterBoundaryPart::closure(const Tensor &p_x, bool p_probe, bool p_measure)
    {
        auto controls = this->controls(p_x);
        GeometryValues values{this->m_blocks, controls, {}, {}};
        // Build the physical branch first to preserve the order of gradient accumulation.
        auto physical = (*this->m_obj_funcs.front())(values);
        for (std::size_t i = 1; i < m_obj_funcs.size(); ++i)
        {
            physical = physical + (*m_obj_funcs[i])(values);
        }
        for (std::size_t i = 0; i < controls.size(); ++i)
        {
            const auto &block = this->m_blocks[i];
            auto [points, normals] = block.geometry(controls[i], i != 0);
            values.m_positions.push_back(std::move(points));
            values.m_normals.push_back(std::move(normals));
        }
        std::vector<Tensor> terms{physical};
        for (const auto &constraint : this->m_constraints_funcs)
        {
            if (p_measure)
            {
                constraint->m_barrier.m_peak = 0;
            }
            auto cost = (*constraint)(values, this->m_tolerance, p_probe, p_measure);
            terms.push_back(cost.requires_grad() || !physical.requires_grad() ? cost : cost + physical * 0);
        }
        return terms;
    }

    Tensor UpdaterBoundaryPart::update()
    {
        int64_t count = 0;
        for (const auto &block : m_blocks)
        {
            if (block.m_active && !block.m_follower)
            {
                count += block.m_origin.size(0);
            }
        }
        auto origin = at::zeros({count, 3}, m_blocks.front().m_origin.options());
        return this->m_update_strategy->solve_update(*this, origin);
    }

    void UpdaterBoundaryPart::update_variables(const Tensor &p_increment)
    {
        const auto part = this->part();
        auto accepted = this->controls(p_increment);
        for (std::size_t i = 0; i < accepted.size(); ++i)
        {
            if (!m_blocks[i].m_active)
            {
                continue;
            }
            auto points = accepted[i].cpu().contiguous();
            detail::require(points.isfinite().all().item<bool>(), "Nonfinite updated controls");
            part->m_meshes[i].set_control_points(points);
        }
        this->m_blocks.clear();
        for (const auto &constraint : this->m_constraints_funcs)
        {
            constraint->clear();
        }
    }

    void UpdaterBoundaryPart::load(const fs::path &p_folder, int p_step)
    {
        for (auto &objective : m_obj_funcs)
        {
            objective->load(p_folder / "objectives" / objective->m_name, p_step);
        }
    }

    void UpdaterBoundaryPart::save(const fs::path &p_folder, int p_step) const
    {
        const auto part = this->part();
        const auto step = std::to_string(p_step);
        fs::create_directories(p_folder);
        Arrays limits;
        for (const auto &mesh : part->m_meshes)
        {
            limits["arr_" + std::to_string(limits.size())] =
                at::full({mesh.control_count()}, m_max_step_length, at::kDouble);
        }
        for (const auto &objective : m_obj_funcs)
        {
            objective->save(p_folder / "objectives" / objective->m_name, p_step);
        }
        for (const auto &constraint : m_constraints_funcs)
        {
            constraint->save(p_folder / "constraints" / constraint->m_barrier.m_name);
        }
        save_npz(p_folder / ("step_length_" + step + ".npz"), limits);
    }
}
