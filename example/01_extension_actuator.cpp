#include "cli/command.h"
#include "optcore/controller.h"
#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/contact.h"
#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/materials/homogeneous_material.h"
#include "shapeopt/objectivefuncs/boundarys.h"
#include "shapeopt/objectivefuncs/distancesurface.h"
#include "shapeopt/objectivefuncs/shapederivative.h"
#include "shapeopt/objectivefuncs/surfacefairness.h"
#include "shapeopt/strategies.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/update_boundary_part.h"
#include "utils/tensor.h"

#include <ATen/TensorOperators.h>
#include <iostream>
#include <torchfea.hpp>

using namespace morphopt;

/// Define the complete two-pressure extension optimization.
///
/// @return Validated controller ready to run or resume.
Controller define_task()
{
    using std::make_unique;

    // 1. Set the task name and output directory.
    const std::string label = "01_extension_actuator";
    const std::string output = "outputs/01_extension_actuator";

    // 2. Define the part and its instance. Surface 0 forms the outer shell and surface 1 bounds the cavity.
    Params params;
    std::vector<Part::Instance> instances{{"actuator-1", {}, {}}};
    auto part =
        std::make_shared<BoundaryPart>("actuator", "surface_0_All", /*seed=*/1., /*order=*/1, std::move(instances));
    // Name, updatable, radius, length, control point spacing, base center, perturbation wavelength, fixed end caps.
    auto outer = CPGEOSurface::initialize_cylinder("surface_0", true, 8., 80., 1., {0., 0., 0.}, 10., true);
    auto inner = CPGEOSurface::initialize_cylinder("surface_1", true, 4., 74., 1., {0., 0., 3.}, 10., false);
    // Reflect the shell and cavity about y = 0 and z = 40, then repeat each sector three times.
    for (auto *surface : {outer.get(), inner.get()})
    {
        surface->add_constraint(CPGEOMirrorConstraint{"xz", 0.});
        surface->add_constraint(CPGEOMirrorConstraint{"xy", 40.});
        surface->add_constraint(CPGEORotationalSymmetryConstraint{{0., 0., 1.}, 3});
    }
    part->add_surface(std::move(outer));
    part->add_surface(std::move(inner));
    params.m_geometry.add_part(part);

    // 3. Apply internal pressure, couple the tip to a reference point, fix the base and enable self-contact.
    auto &fea = params.m_feamodel;
    fea.add_component(make_unique<Pressure>("pressure_1", "actuator-1", "surface_1_All"));
    fea.add_component(make_unique<ReferencePoint>("RP_1", std::array{0., 0., 80.}));
    fea.add_component(make_unique<Couple>("couple_1", "actuator-1", "surface_0_Head", "RP_1"));
    fea.add_component(
        make_unique<BoundaryCondition>("bc_1", "actuator-1", "surface_0_Bottom", std::vector<int64_t>{0, 1, 2}));
    fea.add_component(make_unique<SelfContact>("self_contact_surface_0", "actuator-1", "surface_0_All"));
    fea.add_component(make_unique<SelfContact>("self_contact_surface_1", "actuator-1", "surface_1_All"));

    // 4. Define two independent pressure cases. The self-contact loads use their default parameters.
    torchfea::api::WorkCondition inflate("load_case_1");
    inflate.set_load_parameters("pressure_1",
                                torchfea::api::LoadParameters::pressure(torchfea::api::Tensor::scalar(0.06)));
    fea.add_step(std::move(inflate));
    torchfea::api::WorkCondition deflate("load_case_2");
    deflate.set_load_parameters("pressure_1",
                                torchfea::api::LoadParameters::pressure(torchfea::api::Tensor::scalar(-0.06)));
    fea.add_step(std::move(deflate));
    Solver solver({{"load_case_1"}, {"load_case_2"}});

    // 5. Assign the Neo-Hookean material to the actuator.
    const MaterialModels::NeoHookeanLnJParams rubber{.m_mu = 0.482, .m_kappa = 4.8};
    params.m_materials.add_material(std::make_shared<HomogeneousMaterial>("material_1", "actuator", rubber,
                                                                          /*density=*/1.08e-9));

    // 6. Maximize the difference in axial tip displacement between the two pressure cases.
    auto objective_function =
        [](const ObjectiveFunction::States &p_states, [[maybe_unused]] const DesignVariables &p_design)
    {
        auto displacement_z = [&](const std::string &p_step)
        {
            const auto &state = p_states.at(p_step);
            const auto assembly = state.apply();
            const auto begin = assembly.get_rgc_slice("RP_1").first;
            return morphopt::to_aten(assembly.gc_to_rgc(state.get_gc())).select(0, begin + 2);
        };
        const auto positive = displacement_z("load_case_1");
        const auto negative = displacement_z("load_case_2");
        const auto extension = positive.item<double>();
        ObjectiveFunction::Result result(-positive + negative, {-extension, negative.item<double>()});
        // Track the positive-pressure displacement separately under the original measurement key.
        result.m_measurements.emplace_back("0", extension);
        return result;
    };
    ObjectiveFunction objective({"load_case_1", "load_case_2"}, objective_function);

    // 7. Set the shape update strategy, iteration limit and maximum step length.
    auto strategy = make_unique<AdaptiveShapeUpdate>(
        /*max_solves=*/3, /*initial_tolerance=*/0.05, /*final_tolerance=*/0.,
        /*tightening_increment=*/0.0002, /*violation_tolerance=*/0.1, /*weight_change_limit=*/10.);
    auto update = make_unique<UpdaterBoundaryPart>(part, /*iterations=*/50, /*length=*/0.5, std::move(strategy));
    update->add_objective(make_unique<ShapeDerivative>());

    // 8. Constrain curvature, clearance and the cylindrical envelope.
    update->add_constraint(make_unique<Fairness>(1.));
    update->add_constraint(make_unique<Distance>(std::vector<std::vector<double>>{{2.5, 2.5}, {2.5, 2.5}}));
    update->add_constraint(make_unique<Cylinder>(/*radius=*/10., /*height=*/80., /*bottom=*/0.));
    Updaters updates;
    updates.add_geometry(std::move(update));

    // 9. Assemble the optimization task.
    return Controller(label, output, std::move(params), std::move(solver), std::move(updates), std::move(objective));
}

/// Run the extension example directly or accept an explicit command.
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
