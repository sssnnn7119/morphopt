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

using std::make_shared;
using std::make_unique;

/// Compiled extension task. Each definition runs on the instance used throughout optimization.
struct ThisController : morphopt::Controller
{
    struct Params : morphopt::Params
    {
        struct GeometryParams : morphopt::GeometryParams
        {
            struct Actuator : BoundaryPart
            {
                Actuator() : BoundaryPart("actuator", "surface_0_All", /*seed=*/1., /*order=*/1) {}

                void define_instance() override { set_instances({{"actuator-1", {}, {}}}); }

                /// Register the outer wall first, then the cavities in pressure order.
                void define_surfaces() override
                {
                    // Name, updatable, radius, length, control point spacing, base center, perturbation wavelength, fixed end caps.
                    auto outer =
                        CPGEOSurface::initialize_cylinder("surface_0", true, 8., 80., 1., {0., 0., 0.}, 10., true);
                    auto inner =
                        CPGEOSurface::initialize_cylinder("surface_1", true, 4., 74., 1., {0., 0., 3.}, 10., false);
                    // Reflect the shell and cavity about y = 0 and z = 40, then repeat each sector three times.
                    for (auto *surface : {outer.get(), inner.get()})
                    {
                        surface->add_constraint(CPGEOMirrorConstraint{"xz", 0.});
                        surface->add_constraint(CPGEOMirrorConstraint{"xy", 40.});
                        surface->add_constraint(CPGEORotationalSymmetryConstraint{{0., 0., 1.}, 3});
                    }
                    add_surface(std::move(outer));
                    add_surface(std::move(inner));
                }
            };

            void define_interface() override { add_part(make_shared<Actuator>()); }
        };

        struct FEAParams : morphopt::FEAParams
        {
            void define_interface() override
            {
                add_component(make_unique<Pressure>("pressure_1", "actuator-1", "surface_1_All"));
                add_component(make_unique<ReferencePoint>("RP_1", std::array{0., 0., 80.}));
                add_component(make_unique<Couple>("couple_1", "actuator-1", "surface_0_Head", "RP_1"));
                add_component(make_unique<BoundaryCondition>("bc_1", "actuator-1", "surface_0_Bottom",
                                                             std::vector<int64_t>{0, 1, 2}));
                add_component(make_unique<SelfContact>("self_contact_surface_0", "actuator-1", "surface_0_All"));
                add_component(make_unique<SelfContact>("self_contact_surface_1", "actuator-1", "surface_1_All"));
            }

            void define_steps() override
            {
                torchfea::api::WorkCondition inflate("load_case_1");
                inflate.set_load_parameters(
                    "pressure_1", torchfea::api::LoadParameters::pressure(torchfea::api::Tensor::scalar(0.06)));
                add_step(std::move(inflate));
                torchfea::api::WorkCondition deflate("load_case_2");
                deflate.set_load_parameters(
                    "pressure_1", torchfea::api::LoadParameters::pressure(torchfea::api::Tensor::scalar(-0.06)));
                add_step(std::move(deflate));
            }
        };

        struct MaterialsParams : morphopt::MaterialsParams
        {
            void define_interface() override
            {
                const MaterialModels::NeoHookeanLnJParams rubber{.m_mu = 0.482, .m_kappa = 4.8};
                add_material(make_shared<HomogeneousMaterial>("material_1", "actuator", rubber,
                                                              /*density=*/1.08e-9));
            }
        };

        Params()
            : morphopt::Params(make_unique<GeometryParams>(), make_unique<FEAParams>(), make_unique<MaterialsParams>())
        {
        }
    };

    struct Solver : morphopt::Solver
    {
        Solver() : morphopt::Solver({{"load_case_1"}, {"load_case_2"}}) {}
    };

    struct ObjectiveFunction : morphopt::ObjectiveFunction
    {
        ObjectiveFunction() : morphopt::ObjectiveFunction({"load_case_1", "load_case_2"}) {}

        /// Maximize the difference in axial tip displacement between the two pressure cases.
        Result objective_function(const States &p_states, const DesignVariables &) const override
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
            return Result(-positive + negative, {-positive.item<double>(), negative.item<double>()});
        }

        /// Track positive-pressure displacement independently of the sign used for minimization.
        Json get_metrics(const Result &p_result) const override { return {{"0", -p_result.m_contributions.at(0)}}; }
    };

    struct Updater : Updaters
    {
        struct ShapeUpdate : UpdaterBoundaryPart
        {
            explicit ShapeUpdate(const std::shared_ptr<BoundaryPart> &p_target)
                : UpdaterBoundaryPart(p_target, /*iterations=*/50, /*length=*/0.5,
                                      make_unique<AdaptiveShapeUpdate>(
                                          /*max_solves=*/3, /*initial_tolerance=*/0.05, /*final_tolerance=*/0.,
                                          /*tightening_increment=*/0.0002, /*violation_tolerance=*/0.1,
                                          /*weight_change_limit=*/10.))
            {
            }

            void define_objective() override
            {
                add_objective(make_unique<ShapeDerivative>());

                // Constrain curvature, clearance and the cylindrical envelope.
                add_constraint(make_unique<Fairness>(1.));
                add_constraint(make_unique<Distance>(std::vector<std::vector<double>>{{2.5, 2.5}, {2.5, 2.5}}));
                add_constraint(make_unique<Cylinder>(/*radius=*/10., /*height=*/80., /*bottom=*/0.));
            }
        };

        void define_updater(const morphopt::Params &p_params) override
        {
            add_geometry(make_unique<ShapeUpdate>(p_params.m_geometry->shared_interface<BoundaryPart>("actuator")));
        }
    };

    ThisController()
        : Controller("01_extension_actuator", "outputs/01_extension_actuator", make_unique<Params>(),
                     make_unique<Solver>(), make_unique<Updater>(), make_unique<ObjectiveFunction>())
    {
    }
};

/// Run the extension example directly or accept an explicit command.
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
