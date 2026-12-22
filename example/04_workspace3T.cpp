#include "cli/command.h"
#include "optcore/controller.h"
#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/materials/homogeneous_material.h"
#include "optcore/objectivevars/workspace.h"
#include "shapeopt/objectivefuncs/boundarys.h"
#include "shapeopt/objectivefuncs/distancesurface.h"
#include "shapeopt/objectivefuncs/shapederivative.h"
#include "shapeopt/objectivefuncs/surfacefairness.h"
#include "shapeopt/strategies.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/update_boundary_part.h"

#include <iostream>
#include <torchfea.hpp>

using namespace morphopt;

/// Maximize the planar tip pose workspace of a three-chamber actuator.
///
/// @return Validated controller ready to run or resume.
Controller define_task()
{
    using std::make_unique;

    // 1. Set the task name and output directory.
    const std::string label = "04_workspace3T";
    const std::string output = "outputs/04_workspace3T";

    // 2. Place three cavities along the actuator axis. Only the outer end caps are fixed.
    Params params;
    std::vector<Part::Instance> instances{{"body-1", {}, {}}};
    auto part = std::make_shared<BoundaryPart>("body", "surface_0_All", /*seed=*/1., /*order=*/1, std::move(instances));
    auto outer = CPGEOSurface::initialize_cylinder("surface_0", true, 8., 80., 1., {0., 0., 0.}, 10., true);
    auto lower = CPGEOSurface::initialize_cylinder("surface_1", true, 4., 20., 1., {0., 0., 5.}, -1., false);
    auto middle = CPGEOSurface::initialize_cylinder("surface_2", true, 4., 20., 1., {0., 0., 30.}, -1., false);
    auto upper = CPGEOSurface::initialize_cylinder("surface_3", true, 4., 20., 1., {0., 0., 55.}, -1., false);
    for (auto *surface : {outer.get(), lower.get(), middle.get(), upper.get()})
    {
        surface->add_constraint(CPGEOMirrorConstraint{"xz", 0.});
    }
    part->add_surface(std::move(outer));
    part->add_surface(std::move(lower));
    part->add_surface(std::move(middle));
    part->add_surface(std::move(upper));
    params.m_geometry.add_part(part);

    // 3. Give each cavity an independent pressure and couple the tip to a reference point.
    auto &fea = params.m_feamodel;
    const std::vector<std::string> pressures{"pressure_1", "pressure_2", "pressure_3"};
    fea.add_component(make_unique<Pressure>(pressures[0], "body-1", "surface_1_All"));
    fea.add_component(make_unique<Pressure>(pressures[1], "body-1", "surface_2_All"));
    fea.add_component(make_unique<Pressure>(pressures[2], "body-1", "surface_3_All"));
    fea.add_component(
        make_unique<BoundaryCondition>("base_fixed", "body-1", "surface_0_Bottom", std::vector<int64_t>{0, 1, 2}));
    fea.add_component(make_unique<ReferencePoint>("RP_tip", std::array{0., 0., 80.}));
    fea.add_component(make_unique<Couple>("tip_coupling", "body-1", "surface_0_Head", "RP_tip"));

    // 4. Sample all six faces of the pressure box with a 2 x 2 Gauss rule per face.
    constexpr int order = 2;
    std::vector<std::string> steps;
    for (int i = 1; i <= 6 * order * order; ++i)
    {
        steps.push_back("workspace_1_case_" + std::to_string(i));
    }
    std::vector<Workspace::Input> inputs;
    for (const auto &pressure : pressures)
    {
        inputs.push_back({/*upper=*/0.06, {{pressure, /*column=*/0}}});
    }
    Workspace workspace(Workspace::Kind::Pose, "RP_tip", std::move(inputs), steps, order);
    for (std::size_t i = 0; i < steps.size(); ++i)
    {
        const auto &p = workspace.samples()[i].m_point;
        torchfea::api::WorkCondition step(steps[i]);
        for (std::size_t j = 0; j < pressures.size(); ++j)
        {
            step.set_load_parameters(pressures[j],
                                     torchfea::api::LoadParameters::pressure(torchfea::api::Tensor::scalar(p[j])));
        }
        fea.add_step(std::move(step));
    }
    Solver solver; // Each sample starts from the unloaded state.

    // 5. Assign the same material throughout the solid.
    const MaterialModels::NeoHookeanLnJParams rubber{.m_mu = 0.482, .m_kappa = 4.8};
    params.m_materials.add_material(
        std::make_shared<HomogeneousMaterial>("body_material", "body", rubber, /*density=*/1.08e-9));

    // 6. Integrate the tip pose (ux, uz, ry) using its derivatives with respect to all three pressures.
    auto objective_function =
        [workspace = std::move(workspace)](const ObjectiveFunction::States &p_states, const DesignVariables &)
    { return -workspace(p_states); };
    ObjectiveFunction objective(std::move(steps), std::move(objective_function), pressures);
    objective.m_expression.m_text = "workspace_pose(RP_tip)";

    // 7. Set the shape update strategy, iteration limit and maximum step length.
    auto strategy = make_unique<AdaptiveShapeUpdate>(
        /*max_solves=*/3, /*initial_tolerance=*/0.05, /*final_tolerance=*/0.,
        /*tightening_increment=*/0.0002, /*violation_tolerance=*/0.1, /*weight_change_limit=*/10.);
    auto update = make_unique<UpdaterBoundaryPart>(part, /*iterations=*/50, /*length=*/0.2, std::move(strategy));
    update->add_objective(make_unique<ShapeDerivative>());

    // 8. Apply a uniform clearance to all four surfaces and bound the outer envelope.
    update->add_constraint(make_unique<Fairness>(1.));
    update->add_constraint(make_unique<Distance>(std::vector<std::vector<double>>(4, std::vector<double>(4, 2.5))));
    update->add_constraint(make_unique<Cylinder>(/*radius=*/12., /*height=*/80., /*bottom=*/0.));
    Updaters updates;
    updates.add_geometry(std::move(update));

    // 9. Assemble the optimization task.
    return Controller(label, output, std::move(params), std::move(solver), std::move(updates), std::move(objective));
}

/// Run the workspace example directly or accept an explicit command.
///
/// @param[in] p_argc Argument count.
/// @param[in] p_argv Optional check, run or resume command and its options.
/// @return Zero on success, nonzero on failure.
int main(int p_argc, char **p_argv)
try
{
    if (p_argc > 1)
    {
        return run_cli(p_argc, p_argv, define_task);
    }

    auto controller = define_task();
    controller.m_solver.set_devices({"cuda:0", "cuda:1"});
    controller.optimize("cuda:0", 100);
    return 0;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
