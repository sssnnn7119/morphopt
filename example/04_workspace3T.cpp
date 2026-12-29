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

using std::make_shared;
using std::make_unique;

/// Compiled workspace task. Each definition runs on the instance used throughout optimization.
struct ThisController : morphopt::Controller
{
    // Pressure sampling and objective integration use the same quadrature.
    inline static const std::vector<std::string> pressures{"pressure_1", "pressure_2", "pressure_3"};

    struct PressureDomain : Workspace
    {
        static constexpr int order = 2;

        static std::vector<std::string> cases()
        {
            std::vector<std::string> steps;
            for (int i = 1; i <= 6 * order * order; ++i)
            {
                steps.push_back("workspace_1_case_" + std::to_string(i));
            }
            return steps;
        }

        static std::vector<Input> inputs()
        {
            std::vector<Input> result;
            for (const auto &pressure : pressures)
            {
                result.push_back({/*upper=*/0.06, {{pressure, /*column=*/0}}});
            }
            return result;
        }

        PressureDomain() : Workspace(Kind::Pose, "RP_tip", inputs(), cases(), order) {}
    };

    inline static const PressureDomain workspace{};

    struct Params : morphopt::Params
    {
        struct GeometryParams : morphopt::GeometryParams
        {
            struct Actuator : BoundaryPart
            {
                Actuator() : BoundaryPart("body", "surface_0_All", /*seed=*/1., /*order=*/1) {}

                void define_instance() override { set_instances({{"body-1", {}, {}}}); }

                /// Register the outer wall first, then the cavities in pressure order.
                void define_surfaces() override
                {
                    auto outer =
                        CPGEOSurface::initialize_cylinder("surface_0", true, 8., 80., 1., {0., 0., 0.}, 10., true);
                    auto lower =
                        CPGEOSurface::initialize_cylinder("surface_1", true, 4., 20., 1., {0., 0., 5.}, -1., false);
                    auto middle =
                        CPGEOSurface::initialize_cylinder("surface_2", true, 4., 20., 1., {0., 0., 30.}, -1., false);
                    auto upper =
                        CPGEOSurface::initialize_cylinder("surface_3", true, 4., 20., 1., {0., 0., 55.}, -1., false);
                    for (auto *surface : {outer.get(), lower.get(), middle.get(), upper.get()})
                    {
                        surface->add_constraint(CPGEOMirrorConstraint{"xz", 0.});
                    }
                    add_surface(std::move(outer));
                    add_surface(std::move(lower));
                    add_surface(std::move(middle));
                    add_surface(std::move(upper));
                }
            };

            void define_interface() override { add_part(make_shared<Actuator>()); }
        };

        struct FEAParams : morphopt::FEAParams
        {
            void define_interface() override
            {
                add_component(make_unique<Pressure>(pressures[0], "body-1", "surface_1_All"));
                add_component(make_unique<Pressure>(pressures[1], "body-1", "surface_2_All"));
                add_component(make_unique<Pressure>(pressures[2], "body-1", "surface_3_All"));
                add_component(make_unique<BoundaryCondition>("base_fixed", "body-1", "surface_0_Bottom",
                                                             std::vector<int64_t>{0, 1, 2}));
                add_component(make_unique<ReferencePoint>("RP_tip", std::array{0., 0., 80.}));
                add_component(make_unique<Couple>("tip_coupling", "body-1", "surface_0_Head", "RP_tip"));
            }

            void define_steps() override
            {
                const auto steps = PressureDomain::cases();
                for (std::size_t i = 0; i < steps.size(); ++i)
                {
                    const auto &p = workspace.samples()[i].m_point;
                    torchfea::api::WorkCondition step(steps[i]);
                    for (std::size_t j = 0; j < pressures.size(); ++j)
                    {
                        step.set_load_parameters(
                            pressures[j], torchfea::api::LoadParameters::pressure(torchfea::api::Tensor::scalar(p[j])));
                    }
                    add_step(std::move(step));
                }
            }
        };

        struct MaterialsParams : morphopt::MaterialsParams
        {
            void define_interface() override
            {
                const MaterialModels::NeoHookeanLnJParams rubber{.m_mu = 0.482, .m_kappa = 4.8};
                add_material(make_shared<HomogeneousMaterial>("body_material", "body", rubber, /*density=*/1.08e-9));
            }
        };

        Params()
            : morphopt::Params(make_unique<GeometryParams>(), make_unique<FEAParams>(), make_unique<MaterialsParams>())
        {
        }
    };

    struct Solver : morphopt::Solver
    {
        Solver() = default; // Each sample starts from the unloaded state.
    };

    struct ObjectiveFunction : morphopt::ObjectiveFunction
    {
        ObjectiveFunction() : morphopt::ObjectiveFunction(PressureDomain::cases(), pressures)
        {
            m_expression.m_text = "workspace_pose(RP_tip)";
        }

        /// Integrate the tip pose (ux, uz, ry) using its derivatives with respect to all three pressures.
        Result objective_function(const States &p_states, const DesignVariables &) const override
        {
            return -workspace(p_states);
        }
    };

    struct Updater : Updaters
    {
        struct ShapeUpdate : UpdaterBoundaryPart
        {
            explicit ShapeUpdate(const std::shared_ptr<BoundaryPart> &p_target)
                : UpdaterBoundaryPart(p_target, /*iterations=*/50, /*length=*/0.2,
                                      make_unique<AdaptiveShapeUpdate>(
                                          /*max_solves=*/3, /*initial_tolerance=*/0.05, /*final_tolerance=*/0.,
                                          /*tightening_increment=*/0.0002, /*violation_tolerance=*/0.1,
                                          /*weight_change_limit=*/10.))
            {
            }

            void define_objective() override
            {
                add_objective(make_unique<ShapeDerivative>());

                // Apply a uniform clearance to all four surfaces and bound the outer envelope.
                add_constraint(make_unique<Fairness>(1.));
                add_constraint(make_unique<Distance>(std::vector<std::vector<double>>(4, std::vector<double>(4, 2.5))));
                add_constraint(make_unique<Cylinder>(/*radius=*/12., /*height=*/80., /*bottom=*/0.));
            }
        };

        void define_updater(const morphopt::Params &p_params) override
        {
            add_geometry(make_unique<ShapeUpdate>(p_params.m_geometry->shared_interface<BoundaryPart>("body")));
        }
    };

    ThisController()
        : Controller("04_workspace3T", "outputs/04_workspace3T", make_unique<Params>(), make_unique<Solver>(),
                     make_unique<Updater>(), make_unique<ObjectiveFunction>())
    {
    }
};

/// Run the workspace example directly or accept an explicit command.
///
/// @param[in] p_argc Argument count.
/// @param[in] p_argv Optional check, run or resume command and its options.
/// @return Zero on success, nonzero on failure.
int main(int p_argc, char **p_argv)
try
{
    ThisController controller;
    if (p_argc > 1)
    {
        return run_cli(p_argc, p_argv, &controller);
    }

    controller.m_solver->set_devices({"cuda:0", "cuda:1"});
    controller.optimize("cuda:0", 100);
    return 0;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
