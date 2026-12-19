#include "shapeopt/update_boundary_part.h"

#include "shapeopt/objectivefuncs/boundarys.h"
#include "shapeopt/objectivefuncs/distancesurface.h"
#include "shapeopt/objectivefuncs/shapederivative.h"
#include "shapeopt/objectivefuncs/surfacefairness.h"
#include "shapeopt/strategies.h"
#include "shapeopt/surfaces/grouped_basis.h"

#include "shapeopt/surfaces/npz.h"
#include <algorithm>
#include <numbers>
#include <set>

namespace morphopt
{
    UpdaterBoundaryPart::UpdaterBoundaryPart(const std::shared_ptr<BoundaryPart> &p_part, int p_iterations,
                                             double p_length, std::unique_ptr<UpdateStrategy> p_strategy,
                                             std::unique_ptr<ShapeDerivative> p_objective)
        : BaseUpdater(p_part, p_iterations), m_max_step_length(p_length)
    {
        detail::require(p_iterations > 0 && p_length > 0 && p_strategy && p_objective, "Invalid shape update");
        detail::require(std::ranges::any_of(p_part->m_surfaceinterfaces, &BaseSurface::m_is_updatable),
                        "No updatable surface on " + p_part->m_name);
        m_update_strategy = std::move(p_strategy);
        m_objective_name = "ShapeDerivative_0";
        m_obj_funcs.push_back(std::move(p_objective));
    }

    void UpdaterBoundaryPart::add_constraint(std::unique_ptr<BaseConstraints> p_constraint)
    {
        detail::require(p_constraint && !p_constraint->m_barrier.m_name.empty(), "Missing shape constraint");
        const auto &name = p_constraint->m_barrier.m_name;
        detail::require(
            std::ranges::none_of(m_constraints_funcs, [&](const auto &term) { return term->m_barrier.m_name == name; }),
            "Duplicate shape constraint: " + name);
        if (const auto *distance = dynamic_cast<const Distance *>(p_constraint.get()))
        {
            detail::require(distance->m_min_distance.size() == this->part()->m_surfaceinterfaces.size(),
                            "Invalid min_distance row count");
        }
        m_constraint_weights.push_back({name});
        m_constraints_funcs.push_back(std::move(p_constraint));
    }

    void UpdaterBoundaryPart::add_mirror(CPGEOMirrorConstraint p_mirror)
    {
        const auto part = this->part();
        detail::require(p_mirror.m_surface_index < part->m_surfaceinterfaces.size(), "Invalid CPGEO mirror");
        auto &surface = dynamic_cast<CPGEOSurface &>(*part->m_surfaceinterfaces.at(p_mirror.m_surface_index));
        surface.m_symmetry_constraints.push_back(std::move(p_mirror));
    }

    UpdaterBoundaryPart::~UpdaterBoundaryPart() = default;

    void UpdaterBoundaryPart::reinitialize(const std::string &p_device, const at::Tensor &p_gradient)
    {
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
        Distance *distance = nullptr;
        bool fairness = false;
        for (const auto &constraint : this->m_constraints_funcs)
        {
            if (auto term = dynamic_cast<Distance *>(constraint.get()))
            {
                distance = term;
            }
            fairness |= dynamic_cast<const Fairness *>(constraint.get()) != nullptr;
        }
        int64_t offset = 0;
        for (std::size_t i = 0; i < meshes.size(); ++i)
        {
            const bool active = part->m_surfaceinterfaces[i]->m_is_updatable;
            const auto n = static_cast<int64_t>(meshes[i].m_snapshot->m_control_mesh.m_vertex_count);
            auto field = active ? p_gradient.narrow(0, offset, n) : at::zeros({n, 3}, p_gradient.options());
            m_blocks.emplace_back(meshes[i], field, device, active, fairness);
            if (active)
            {
                offset += n;
            }
        }
        detail::require(offset == p_gradient.size(0), "Unexpected geometry gradient size");
        if (distance)
        {
            distance->initialize(this->m_blocks);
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
            const auto size = block.m_origin.size(0);
            auto controls = block.m_origin + move.narrow(0, offset, size);
            auto projected = block.project(controls);
            result.push_back(projected);
            offset += size;
        }
        return result;
    }

    std::vector<Tensor> UpdaterBoundaryPart::closure(const Tensor &p_x, bool p_probe, bool p_measure)
    {
        auto controls = this->controls(p_x);
        GeometryValues values{this->m_blocks, controls, {}, {}};
        // Build the physical branch first to preserve the order of gradient accumulation.
        auto physical = (*this->m_obj_funcs.front())(values);
        for (std::size_t i = 0; i < controls.size(); ++i)
        {
            const auto &block = this->m_blocks[i];
            auto field = (*block.m_basis)(controls[i]).unbind(1);
            auto n = at::cross(field[1], i ? field[0] : -field[0], 1);
            values.m_normals.push_back(n / (n.norm(2, 1, true) + 1e-8));
            values.m_positions.push_back(field[2]);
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

        std::vector<Tensor> gradients;
        for (const auto &block : this->m_blocks)
        {
            gradients.push_back(block.m_gradient);
        }
        auto origin = at::zeros_like(at::cat(gradients));
        return this->m_update_strategy->solve_update(*this, origin);
    }

    void UpdaterBoundaryPart::update_variables(const Tensor &p_increment)
    {
        const auto part = this->part();
        auto accepted = this->controls(p_increment);
        for (std::size_t i = 0; i < accepted.size(); ++i)
        {
            auto points = accepted[i].cpu().contiguous();
            detail::require(points.isfinite().all().item<bool>(), "Nonfinite updated controls");
            check_cpgeo(cpgeo_surface_set_control_points(part->m_meshes[i].m_model.get(), points.data_ptr<double>(),
                                                         points.size(0), false),
                        "update controls");
        }
        this->m_blocks.clear();
        for (const auto &constraint : this->m_constraints_funcs)
        {
            if (auto distance = dynamic_cast<Distance *>(constraint.get()))
            {
                distance->clear();
            }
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
                at::full({long(mesh.m_snapshot->m_control_mesh.m_vertex_count)}, m_max_step_length, at::kDouble);
        }
        save_npz(p_folder / ("step_length_" + step + ".npz"), limits);
    }
}
