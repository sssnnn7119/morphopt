#include "opt_runner.h"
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
#include "shapeopt/update_boundary_part.h"

#include <iostream>

namespace
{
    using namespace morphopt;

    /// Define the complete two-pressure bending optimization.
    ///
    /// @return Validated controller ready to run or resume.
    Controller define_task()
    {
        using std::make_unique;

        // 1. Set the task name, output directory and compute device.
        const std::string label = "03_bending_actuator";
        const std::string output = "outputs/03_bending_actuator";
        const std::string device = "cuda:0";

        // 2. Define the part and its instance. Surface 0 forms the outer shell and surface 1 bounds the cavity.
        Params params;
        std::vector<Part::Instance> instances{{"actuator-1", {}, {}}};
        auto part =
            std::make_shared<BoundaryPart>("actuator", "surface_0_All", /*seed=*/1., /*order=*/1, std::move(instances));
        // Name, updatable, radius, length, control point spacing, base center, perturbation wavelength, fixed end caps.
        part->add_surface(make_unique<CPGEOSurface>("surface_0", true, 8., 80., 1., std::array{0., 0., 0.}, 10., true));
        part->add_surface(
            make_unique<CPGEOSurface>("surface_1", true, 4., 74., 1., std::array{0., 0., 3.}, 10., false));
        params.m_geometry.add_part(part);

        // 3. Apply internal pressure, couple the tip to a reference point, fix the base and enable self-contact.
        auto &fea = params.m_feamodel;
        fea.add_component(make_unique<Pressure>("pressure_1", "actuator-1", "surface_1_All"));
        fea.add_component(make_unique<ReferencePoint>("RP_1", std::array{0., 0., 80.}, /*sensitivity=*/true));
        fea.add_component(make_unique<Couple>("couple_1", "actuator-1", "surface_0_Head", "RP_1"));
        fea.add_component(
            make_unique<BoundaryCondition>("bc_1", "actuator-1", "surface_0_Bottom", std::vector<int64_t>{0, 1, 2}));
        fea.add_component(make_unique<SelfContact>("self_contact_surface_0", "actuator-1", "surface_0_All"));
        fea.add_component(make_unique<SelfContact>("self_contact_surface_1", "actuator-1", "surface_1_All"));

        // 4. Solve the positive and negative pressure cases independently from the initial state.
        fea.add_step("load_case_1", {{"pressure_1", {0.06}}});
        fea.add_step("load_case_2", {{"pressure_1", {-0.06}}});
        Solver solver({device}, {{"load_case_1"}, {"load_case_2"}});

        // 5. Assign the material and enable sensitivity analysis for its parameters.
        const MaterialModels::NeoHookeanLnJParams rubber{.m_mu = 0.482, .m_kappa = 4.8};
        params.m_materials.add_material(make_unique<HomogeneousMaterial>("material_1", "actuator", rubber,
                                                                         /*density=*/1.08e-9, /*sensitivity=*/true));

        // 6. Maximize the difference in tip rotation about the Y axis between the two pressure cases.
        auto objective_function =
            [](const ObjectiveFunction::States &p_states, [[maybe_unused]] const DesignVariables &p_design)
        {
            auto rotation_y = [&](const std::string &p_step)
            {
                const auto &state = p_states.at(p_step);
                const auto &assembly = state.apply();
                const auto begin = assembly.get_rgc_slice("RP_1").first;
                return assembly.gc_to_rgc(state.m_gc).select(0, begin + 4);
            };
            return -rotation_y("load_case_1") + rotation_y("load_case_2");
        };
        ObjectiveFunction objective({"load_case_1", "load_case_2"}, objective_function);

        // 7. Set the shape update strategy, iteration limit and maximum step length.
        auto strategy = make_unique<AdaptiveShapeUpdate>(
            /*max_solves=*/3, /*initial_tolerance=*/0.05, /*final_tolerance=*/0.,
            /*tightening_increment=*/0.0002, /*violation_tolerance=*/0.1, /*weight_change_limit=*/10.);
        auto update = make_unique<UpdaterBoundaryPart>(part, /*iterations=*/50, /*length=*/0.5, std::move(strategy),
                                                       make_unique<ShapeDerivative>());

        // 8. Constrain curvature, clearance and the cylindrical envelope. Enforce symmetry across two planes.
        update->add_constraint(make_unique<Fairness>(1.));
        update->add_constraint(make_unique<Distance>(std::vector<std::vector<double>>{{2.5, 2.5}, {2.5, 2.5}}));
        update->add_constraint(make_unique<Cylinder>(/*radius=*/10., /*height=*/80., /*bottom=*/0.));
        for (std::size_t index = 0; index < 2; ++index)
        {
            update->add_mirror({index, "xz", 0.});
            update->add_mirror({index, "xy", 40.});
        }
        Updaters updates(device);
        updates.add_geometry(std::move(update));

        // 9. Assemble the optimization task.
        return Controller(label, output, device, std::move(params), std::move(solver), std::move(updates),
                          std::move(objective));
    }
}

/// Run the compiled task without a .morph input file.
///
/// @param[in] p_argc Argument count.
/// @param[in] p_argv Program, command and optional execution overrides.
/// @return Zero on success.
int main(int p_argc, char **p_argv)
{
    try
    {
        auto task = define_task();
        if (p_argc == 2 && std::string_view(p_argv[1]) == "check")
        {
            std::cout << "Validated " << task.m_label << '\n';
            return 0;
        }
        return morphopt::optimize(p_argc, p_argv, std::move(task));
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
