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
    UpdaterBoundaryPart::UpdaterBoundaryPart(const Json &p_update, BoundaryPart &p_part)
        : BaseUpdater(p_part, detail::count(p_update, "max_step_iter")), m_part(p_part),
          m_max_step_length(detail::positive(p_update, "max_step_length"))
    {
        using namespace detail;
        const auto &surfaces = p_part.m_surfaceinterfaces;
        require(std::ranges::any_of(surfaces, &BaseSurface::m_is_updatable),
                "No updatable surface on " + p_part.m_name);
        const auto &strategy = p_update.at("update_strategy");
        require(text(strategy, "type") == "AdaptiveShapeUpdate", "Unsupported update strategy");
        this->m_update_strategy = std::make_unique<AdaptiveShapeUpdate>(strategy.at("params"));

        const auto &terms = p_update.at("objective_functions");
        require(terms.is_array() && terms.size() == 1 && text(terms.at(0), "type") == "ShapeDerivative",
                "Expected one ShapeDerivative");
        this->m_objective_name = "ShapeDerivative_0";
        this->m_obj_funcs.push_back(std::make_unique<ShapeDerivative>(terms.at(0).at("params")));
        std::set<std::string> names;
        for (const auto &constraint : p_update.at("constraints"))
        {
            const auto type = text(constraint, "type");
            const auto &settings = constraint.at("params");
            auto name = type + "_0";
            require(names.insert(name).second, "Duplicate shape constraint: " + name);
            this->m_constraint_weights.push_back({name});
            if (type == "Fairness")
            {
                this->m_constraints_funcs.push_back(std::make_unique<Fairness>(settings));
            }
            else if (type == "Cylinder")
            {
                this->m_constraints_funcs.push_back(std::make_unique<Cylinder>(settings));
            }
            else if (type == "Distance")
            {
                this->m_constraints_funcs.push_back(std::make_unique<Distance>(settings, surfaces.size()));
            }
            else
            {
                throw std::invalid_argument("Unsupported shape constraint: " + type);
            }
            this->m_constraints_funcs.back()->m_barrier.m_name = name;
        }
        for (const auto &mirror : p_update.at("symmetry_constraints"))
        {
            CPGEOMirrorConstraint constraint(mirror, surfaces.size());
            auto &surface = dynamic_cast<CPGEOSurface &>(*surfaces.at(constraint.m_surface_index));
            surface.m_symmetry_constraints.push_back(std::move(constraint));
        }
    }

    UpdaterBoundaryPart::~UpdaterBoundaryPart() = default;

    void UpdaterBoundaryPart::reinitialize(const std::string &p_device)
    {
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
        const auto &meshes = this->m_part.m_meshes;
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
        for (std::size_t i = 0; i < meshes.size(); ++i)
        {
            this->m_blocks.emplace_back(meshes[i], device, this->m_part.m_surfaceinterfaces[i]->m_is_updatable,
                                        fairness);
        }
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
        auto accepted = this->controls(p_increment);
        for (std::size_t i = 0; i < accepted.size(); ++i)
        {
            auto points = accepted[i].cpu().contiguous();
            detail::require(points.isfinite().all().item<bool>(), "Nonfinite updated controls");
            check_cpgeo(cpgeo_surface_set_control_points(this->m_part.m_meshes[i].m_model.get(),
                                                         points.data_ptr<double>(), points.size(0), false),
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
        const auto step = std::to_string(p_step);
        fs::create_directories(p_folder);
        Arrays limits;
        for (const auto &mesh : m_part.m_meshes)
        {
            limits["arr_" + std::to_string(limits.size())] =
                at::full({long(mesh.m_snapshot->m_control_mesh.m_vertex_count)}, m_max_step_length, at::kDouble);
        }
        save_npz(p_folder / ("step_length_" + step + ".npz"), limits);
    }
}
