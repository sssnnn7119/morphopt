#include "cli/command.h"
#include "optcore/controller.h"
#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/contact.h"
#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/fea/spring.h"
#include "optcore/modelparams/parts/cad_part.h"
#include "optcore/strategies.h"
#include "simp/objectivefuncs/boundarys.h"
#include "simp/objectivefuncs/sensitivity.h"
#include "simp/objectivefuncs/volfrac.h"
#include "simp/simpmaterial.h"
#include "simp/update_simpmaterial.h"
#include "utils/tensor.h"

#include <cmath>
#include <iostream>
#include <torchfea.hpp>

using namespace morphopt;

using std::make_shared;
using std::make_unique;

/// Compiled gripper task. Each definition runs on the instance used throughout optimization.
struct ThisController : morphopt::Controller
{
    struct Params : morphopt::Params
    {
        struct GeometryParams : morphopt::GeometryParams
        {
            struct Gripper : CADPart
            {
                Gripper() : CADPart("gripper") {}

                void define_instance() override { set_instances({{"upper", {}, {}}}); }

                /// Keep the feature order consistent with the numbered faces used by the loads.
                void define_operations() override
                {
                    Json document = {{"version", 1},
                                     {"mesh_size", 0.6},
                                     {"exterior_surface", "extern"},
                                     {"operations", Json::array()},
                                     {"sets", Json::array()}};
                    // Box values are the lower corner followed by the three side lengths.
                    auto add_operation = [&](const char *p_type, const char *p_id, const std::vector<double> &p_values,
                                             const std::vector<std::string> &p_inputs = {})
                    {
                        document["operations"].push_back(
                            {{"type", p_type}, {"id", p_id}, {"values", p_values}, {"inputs", p_inputs}, {"step", ""}});
                    };
                    add_operation("Box", "domain", {0., 0., 0., 40., 20., 1.});
                    add_operation("Box", "opening", {28., 0., 0., 12., 7., 1.});
                    add_operation("Cut", "cut_opening", {}, {"domain", "opening"});
                    add_operation("Box", "clamp", {-1., 16., 0., 1., 4., 1.});
                    add_operation("Fuse", "join_clamp", {}, {"cut_opening", "clamp"});
                    add_operation("Box", "input", {-1., 0., 0., 1., 2., 1.});
                    add_operation("Fuse", "join_input", {}, {"join_clamp", "input"});
                    add_operation("Box", "jaw", {37., 6., 0., 3., 1., 1.});
                    add_operation("Fuse", "join_jaw", {}, {"join_input", "jaw"});
                    set_history(torchfea::api::CADHistory(document.dump()), /*order=*/2);
                }
            };

            void define_interface() override { add_part(make_shared<Gripper>()); }
        };

        struct FEAParams : morphopt::FEAParams
        {
            void define_interface() override
            {
                add_component(
                    make_unique<BoundaryCondition>("clamp", "upper", "face_6_nodes", std::vector<int64_t>{0, 1}));
                add_component(make_unique<BoundaryCondition>("plane_strain", "upper", "all", std::vector<int64_t>{2}));
                add_component(
                    make_unique<BoundaryCondition>("symmetry", "upper", "face_8_nodes", std::vector<int64_t>{1}));

                // Guide the input along X. Allow the jaw to translate in the plane and rotate about Z.
                add_component(make_unique<ReferencePoint>("RP_input", std::array{-1., 1., 0.5}));
                add_component(make_unique<Couple>("input_coupling", "upper", "face_7_nodes", "RP_input"));
                add_component(make_unique<ReferencePointBoundaryCondition>("input_guide", "RP_input",
                                                                           std::vector<int64_t>{1, 2, 3, 4, 5}));
                add_component(make_unique<PenaltyDoF>("pull_x", "RP_input", /*dof=*/0, "rp"));
                add_component(make_unique<ReferencePoint>("RP_tip", std::array{38.5, 6., 0.5}));
                add_component(make_unique<Couple>("tip_coupling", "upper", "face_13_nodes", "RP_tip"));
                add_component(
                    make_unique<ReferencePointBoundaryCondition>("tip_guide", "RP_tip", std::vector<int64_t>{2, 3, 4}));
                add_component(make_unique<SelfContact>("contact_self_1", "upper", "extern"));
                add_component(make_unique<SpringToGround>("spring_1", "RP_tip"));
            }

            void define_steps() override
            {
                torchfea::api::WorkCondition close("close");
                const auto pull = torchfea::api::LoadParameters::penalty_dof(
                    /*stiffness=*/torchfea::api::Tensor::scalar(1000.), /*target=*/torchfea::api::Tensor::scalar(-1.));
                const auto rest_length = torchfea::api::Tensor::scalar(0.);
                const auto spring = torchfea::api::LoadParameters::spring_rp_point(
                    /*stiffness=*/torchfea::api::Tensor::scalar(0.01), &rest_length,
                    /*anchor=*/torchfea::api::Tensor({38.5, 6., 0.5}, {3}));
                close.set_load_parameters("pull_x", pull);
                close.set_load_parameters("spring_1", spring);
                add_step(std::move(close));
            }
        };

        struct MaterialsParams : morphopt::MaterialsParams
        {
            void define_interface() override
            {
                const MaterialModels::NeoHookeanLnJParams solid{.m_mu = 0.48, .m_kappa = 4.8};
                const std::array bounds{-1., 40., 0., 20., 0., 1.};
                add_material(make_shared<SIMP_BSPFieldMaterials>("body", "gripper", solid, /*density=*/1.08e-9,
                                                                 /*simp_ratio_min=*/1e-5, bounds, /*resolution=*/0.6,
                                                                 /*degree=*/1, /*initial_logit=*/std::log(0.3 / 0.7),
                                                                 /*void_penalty=*/0., /*material_penalty=*/8, "C3D4"));
            }
        };

        Params()
            : morphopt::Params(make_unique<GeometryParams>(), make_unique<FEAParams>(), make_unique<MaterialsParams>())
        {
        }
    };

    struct Solver : morphopt::Solver
    {
        Solver() = default;
    };

    struct ObjectiveFunction : morphopt::ObjectiveFunction
    {
        ObjectiveFunction() : morphopt::ObjectiveFunction({"close"}) {}

        /// Minimize the signed Y displacement of the jaw and record both displacements in the history.
        Result objective_function(const States &p_states, const DesignVariables &) const override
        {
            const auto &state = p_states.at("close");
            const auto assembly = state.apply();
            const auto motion = morphopt::to_aten(assembly.gc_to_rgc(state.get_gc()));
            const auto tip_y = motion.select(0, assembly.get_rgc_slice("RP_tip").first + 1);
            const auto input_x = motion.select(0, assembly.get_rgc_slice("RP_input").first);
            const auto value = tip_y.item<double>();
            Result result(tip_y, {value});
            result.m_measurements = {{"0", value}, {"1", input_x.item<double>()}};
            return result;
        }
    };

    struct Updater : Updaters
    {
        struct DensityUpdate : UpdaterSIMPMaterial
        {
            explicit DensityUpdate(const std::shared_ptr<SIMP_BSPFieldMaterials> &p_target)
                : UpdaterSIMPMaterial(p_target, /*iterations=*/50, /*length=*/0.35, make_unique<FixedUpdate>(1.))
            {
            }

            void define_objective() override
            {
                add_objective(make_unique<Sensitivity>());
                add_constraint(make_unique<MinValue>(-15., /*threshold=*/0., /*power=*/2));
                add_constraint(make_unique<MaxValue>(15., /*threshold=*/0., /*power=*/2));
                add_constraint(make_unique<VolFrac>(0.4, 0.4, "C3D4", /*penalty=*/100.));
            }
        };

        void define_updater(const morphopt::Params &p_params) override
        {
            add_material(
                make_unique<DensityUpdate>(p_params.m_materials->shared_interface<SIMP_BSPFieldMaterials>("body")));
        }
    };

    ThisController()
        : Controller("05_gripper", "outputs/05_gripper", make_unique<Params>(), make_unique<Solver>(),
                     make_unique<Updater>(), make_unique<ObjectiveFunction>())
    {
    }
};

/// Run the gripper example directly or accept an explicit command.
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

    controller.m_solver->set_devices({"cuda:0"});
    controller.optimize("cuda:0", 100);
    return 0;
}
catch (const std::exception &error)
{
    std::cerr << error.what() << '\n';
    return 1;
}
