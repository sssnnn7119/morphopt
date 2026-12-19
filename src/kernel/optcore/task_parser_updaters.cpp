#include "optcore/task_parser.h"
#include "shapeopt/objectivefuncs/boundarys.h"
#include "shapeopt/objectivefuncs/distancesurface.h"
#include "shapeopt/objectivefuncs/shapederivative.h"
#include "shapeopt/objectivefuncs/surfacefairness.h"
#include "shapeopt/strategies.h"
#include "shapeopt/update_boundary_part.h"
#include "codesign/update_offset_boundary_part.h"
#include "codesign/constraints.h"
#include "shapeopt/objectivefuncs/volumemaximization.h"
#include "shapeopt/surfaces/bsp_surface.h"

#include "simp/objectivefuncs/boundarys.h"
#include "simp/objectivefuncs/volfrac.h"
#include "simp/objectivefuncs/sensitivity.h"
#include "simp/objectivefuncs/densityfield.h"
#include "simp/update_simpmaterial.h"

namespace morphopt
{
    using detail::require;

    Updaters TaskParser::parse_updaters(const Json &p_settings, Params &p_params)
    {
        Updaters updates;
        for (const auto &update : p_settings.at("geometry"))
        {
            const auto name = text(update, "part_name");
            require(p_params.m_geometry.has_interface(name), "Unknown updater part: " + name);
            auto part = std::dynamic_pointer_cast<BoundaryPart>(p_params.m_geometry.interface_ptr(name));
            require(part != nullptr, "Expected BoundaryPart for updater: " + name);
            updates.add_geometry(parse_boundary_update(update, part));
        }
        for (const auto &update : p_settings.at("materials"))
        {
            const auto name = text(update, "material_name");
            auto material = std::dynamic_pointer_cast<SIMP_BSPFieldMaterials>(p_params.m_materials.interface_ptr(name));
            require(material != nullptr, "Expected SIMP material for updater: " + name);
            const auto &strategy = update.at("update_strategy");
            require(text(strategy, "type") == "FixedUpdate", "Unsupported material update strategy");
            const auto &terms = update.at("objective_functions");
            auto updater = std::make_unique<UpdaterSIMPMaterial>(
                material, count(update, "max_step_iter"), positive(update, "max_step_length"),
                std::make_unique<FixedUpdate>(strategy.at("params").value("value", 1.)),
                update.value("if_update", true));
            for (const auto &term : terms)
            {
                const auto type = text(term, "type");
                const auto &params = term.at("params");
                if (type == "Sensitivity")
                {
                    updater->add_objective(std::make_unique<Sensitivity>());
                }
                else if (type == "QuadraticSensitivity")
                {
                    updater->add_objective(std::make_unique<QuadraticSensitivity>(params.value("memory_size", 10)));
                }
                else if (type == "DensityFieldMinimize")
                {
                    updater->add_objective(std::make_unique<DensityFieldMinimize>(params.value("scale", 1e-7)));
                }
                else
                {
                    throw std::invalid_argument("Unsupported material objective: " + type);
                }
            }
            for (const auto &constraint : update.at("constraints"))
            {
                const auto type = text(constraint, "type");
                const auto &settings = constraint.at("params");
                if (type == "MinValue")
                {
                    updater->add_constraint(std::make_unique<MinValue>(
                        settings.at("xmin").get<double>(), settings.value("threshold", 0.), settings.value("p", 3)));
                }
                else if (type == "MaxValue")
                {
                    updater->add_constraint(std::make_unique<MaxValue>(
                        settings.at("xmax").get<double>(), settings.value("threshold", 0.), settings.value("p", 3)));
                }
                else if (type == "VolFrac")
                {
                    updater->add_constraint(std::make_unique<VolFrac>(
                        settings.at("volfrac_min").get<double>(), settings.at("volfrac_max").get<double>(),
                        text(settings, "elementname"), positive(settings, "penalty")));
                }
                else
                {
                    throw std::invalid_argument("Unsupported material constraint: " + type);
                }
            }
            updates.add_material(std::move(updater));
        }
        return updates;
    }

    std::unique_ptr<UpdaterBoundaryPart> TaskParser::parse_boundary_update(const Json &p_update,
                                                                           const std::shared_ptr<BoundaryPart> &p_part)
    {
        const auto &strategy = p_update.at("update_strategy");
        const auto &policy = strategy.at("params");
        std::unique_ptr<UpdateStrategy> schedule;
        const auto type = text(strategy, "type");
        if (type == "FixedUpdate")
        {
            schedule = std::make_unique<FixedUpdate>(policy.value("value", 1.));
        }
        else if (type == "SensitivityShapeUpdate")
        {
            schedule = std::make_unique<SensitivityShapeUpdate>();
        }
        else if (type == "AdaptiveShapeUpdate")
        {
            schedule = std::make_unique<AdaptiveShapeUpdate>(
                count(policy, "max_solves"), policy.at("initial_tolerance").get<double>(),
                policy.at("final_tolerance").get<double>(), positive(policy, "tightening_increment"),
                positive(policy, "violation_tolerance"), positive(policy, "weight_change_limit"));
        }
        else
        {
            throw std::invalid_argument("Unsupported shape update strategy");
        }
        const auto &terms = p_update.at("objective_functions");
        const auto iterations = count(p_update, "max_step_iter");
        const auto length = positive(p_update, "max_step_length");
        std::unique_ptr<UpdaterBoundaryPart> update;
        if (auto offset = std::dynamic_pointer_cast<OffsetBoundaryPart>(p_part))
        {
            update = std::make_unique<UpdaterOffsetBoundaryPart>(offset, iterations, length, std::move(schedule));
        }
        else
        {
            update = std::make_unique<UpdaterBoundaryPart>(p_part, iterations, length, std::move(schedule));
        }
        for (const auto &term : terms)
        {
            const auto type = text(term, "type");
            if (type == "ShapeDerivative")
            {
                update->add_objective(std::make_unique<ShapeDerivative>());
            }
            else if (type == "QuadraticShapeDerivative")
            {
                update->add_objective(
                    std::make_unique<QuadraticShapeDerivative>(term.at("params").value("memory_size", 10)));
            }
            else
            {
                throw std::invalid_argument("Unsupported shape objective: " + type);
            }
        }
        for (const auto &constraint : p_update.at("constraints"))
        {
            const auto type = text(constraint, "type");
            const auto &settings = constraint.at("params");
            if (type == "Fairness")
            {
                update->add_constraint(std::make_unique<Fairness>(positive(settings, "max_curvature")));
            }
            else if (type == "Cylinder")
            {
                update->add_constraint(std::make_unique<Cylinder>(
                    positive(settings, "radius"), positive(settings, "height"), settings.at("bottom").get<double>()));
            }
            else if (type == "MinRadius")
            {
                update->add_constraint(std::make_unique<MinRadius>(positive(settings, "radius")));
            }
            else if (type == "VolumeMaximization")
            {
                auto index = settings.at("surf_idx").get<std::size_t>();
                require(dynamic_cast<const CPGEOSurface *>(p_part->m_surfaceinterfaces.at(index).get()),
                        "VolumeMaximization requires a CPGEO surface");
                update->add_constraint(std::make_unique<VolumeMaximization>(index, settings.value("weight", 1.)));
            }
            else if (type == "InwardCurvatureRadius" || type == "OffsetSurfaceMinThickness")
            {
                std::unique_ptr<OffsetConstraint> term;
                if (type == "InwardCurvatureRadius")
                {
                    auto radius = std::make_unique<InwardCurvatureRadius>();
                    radius->m_margin = settings.value("margin", radius->m_margin);
                    radius->m_margin_ratio = settings.value("margin_ratio", radius->m_margin_ratio);
                    term = std::move(radius);
                }
                else
                {
                    auto thickness = std::make_unique<OffsetSurfaceMinThickness>();
                    if (settings.contains("min_distance") && !settings.at("min_distance").is_null())
                    {
                        thickness->m_min_distance = positive(settings, "min_distance");
                    }
                    thickness->m_search_ratio = settings.value("search_ratio", thickness->m_search_ratio);
                    thickness->m_normal_opposition_thre =
                        settings.value("normal_opposition_thre", thickness->m_normal_opposition_thre);
                    thickness->m_normal_min = settings.value("normal_min", thickness->m_normal_min);
                    thickness->m_normal_max = settings.value("normal_max", thickness->m_normal_max);
                    term = std::move(thickness);
                }
                term->m_surface_start = settings.value("surface_start", term->m_surface_start);
                if (settings.contains("surface_ids") && !settings.at("surface_ids").is_null())
                {
                    term->m_surface_ids = settings.at("surface_ids").get<std::vector<int>>();
                }
                term->m_barrier_thre_ratio = settings.value("barrier_thre_ratio", term->m_barrier_thre_ratio);
                term->m_barrier_ratio = settings.value("barrier_ratio", term->m_barrier_ratio);
                term->m_p = settings.value("p", term->m_p);
                term->m_penalty_scale = settings.value("penalty_scale", term->m_penalty_scale);
                term->m_hard_violation_beta = settings.value("hard_violation_beta", term->m_hard_violation_beta);
                term->m_normal_sign = settings.value("normal_sign", term->m_normal_sign);
                update->add_constraint(std::move(term));
            }
            else if (type == "Distance")
            {
                const auto &matrix = settings.at("min_distance");
                update->add_constraint(std::make_unique<Distance>(matrix.get<std::vector<std::vector<double>>>()));
            }
            else
            {
                throw std::invalid_argument("Unsupported shape constraint: " + type);
            }
        }
        bind_symmetries(*p_part, p_update.at("symmetry_constraints"));
        return update;
    }

    void TaskParser::bind_symmetries(BoundaryPart &p_part, const Json &p_constraints)
    {
        for (const auto &constraint : p_constraints)
        {
            const auto &index = constraint.at("surface_index");
            require(index.is_number_unsigned(), "Invalid symmetry surface index");
            const auto id = index.get<std::size_t>();
            const auto &params = constraint.at("params");
            const auto type = text(constraint, "type");
            if (type == "CPGEORelation" || type == "BspRelation")
            {
                const auto target = constraint.at("related_surface_index").get<std::size_t>();
                const auto &source = p_part.m_surfaceinterfaces.at(id);
                require((type == "BspRelation") == bool(dynamic_cast<const BspSurface *>(source.get())),
                        "Surface type does not match " + type);
                p_part.add_relation(
                    SurfaceRelationConstraint(id, target, params.value("pose", std::array<double, 6>{})));
            }
            else if (type.starts_with("Bsp"))
            {
                auto bsp = std::dynamic_pointer_cast<BspSurface>(p_part.m_surfaceinterfaces.at(id));
                require(bsp != nullptr, "Expected a B-spline surface for " + type);
                if (type == "BspMirror")
                {
                    bsp->add_constraint(BspMirrorConstraint{text(params, "plane"), params.value("offset", 0.)});
                }
                else if (type == "BspRotation")
                {
                    bsp->add_constraint(BspRotationalSymmetryConstraint{count(params, "order")});
                }
                else if (type == "BspZMirror")
                {
                    bsp->add_constraint(BspZMirrorConstraint{});
                }
                else if (type == "BspZAntisymmetry")
                {
                    bsp->add_constraint(BspZAntisymmetryConstraint{});
                }
                else if (type == "BspZPeriodic")
                {
                    bsp->add_constraint(BspZPeriodicityConstraint{count(params, "periods")});
                }
                else
                {
                    throw std::invalid_argument("Unsupported symmetry: " + type);
                }
            }
            else if (type == "CPGEOMirror")
            {
                p_part.add_symmetry(
                    CPGEOMirrorConstraint(id, text(params, "plane"), params.at("offset").get<double>()));
            }
            else if (type == "CPGEORotation")
            {
                std::array<double, 3> axis{};
                if (params.at("axis").is_string())
                {
                    const auto direction = text(params, "axis");
                    const auto dim = std::string_view("xyz").find(direction);
                    require(direction.size() == 1 && dim < 3, "Invalid rotation axis");
                    axis[dim] = 1;
                }
                else
                {
                    axis = xyz(params, "axis");
                }
                p_part.add_symmetry(
                    CPGEORotationalSymmetryConstraint(id, axis, count(params, "order"), xyz(params, "center")));
            }
            else
            {
                throw std::invalid_argument("Unsupported symmetry: " + type);
            }
        }
    }
}
