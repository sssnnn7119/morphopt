#include "optcore/controller.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/materials/homogeneous_material.h"
#include "shapeopt/objectivefuncs/shapederivative.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/update_boundary_part.h"

#include <stdexcept>

namespace
{
    using namespace morphopt;

    struct Wall : BspSurface
    {
        Wall() : BspSurface("surface_0", true, 4., 30., 1.) {}
    };

    struct Body : BoundaryPart
    {
        Body() : BoundaryPart("body", "surface_0_All", 1., 1) {}
        void define_instance() override { set_instances({{"tip", {}, {}}}); }
        void define_surfaces() override { add_surface(std::make_unique<Wall>()); }
    };

    struct Geometry : GeometryParams
    {
        void define_interface() override { add_part(std::make_shared<Body>()); }
    };

    struct Loads : FEAParams
    {
        void define_interface() override { add_component(std::make_unique<Pressure>("load", "tip", "surface_0_All")); }
        void define_steps() override
        {
            torchfea::api::WorkCondition step("inflate");
            step.set_load_parameters("load",
                                     torchfea::api::LoadParameters::pressure(torchfea::api::Tensor::scalar(.06)));
            add_step(std::move(step));
        }
    };

    struct Rubber : MaterialsParams
    {
        void define_interface() override
        {
            const MaterialModels::NeoHookeanLnJParams rubber{.m_mu = 0.482, .m_kappa = 4.8};
            add_material(std::make_shared<HomogeneousMaterial>("material", "body", rubber, 1.08e-9, true));
        }
    };

    struct Model : Params
    {
        Model() : Params(std::make_unique<Geometry>(), std::make_unique<Loads>(), std::make_unique<Rubber>()) {}
    };

    struct CpuSolver : Solver
    {
        void configure(const FEAParams &p_fea) override
        {
            Solver::configure(p_fea);
            set_devices({"cpu"});
        }
    };

    struct TrialDerivative : ShapeDerivative
    {
        TrialDerivative() { m_name = "Trial"; }
    };

    struct Update : UpdaterBoundaryPart
    {
        explicit Update(const std::shared_ptr<Body> &p_body)
            : UpdaterBoundaryPart(p_body, 3, .1, std::make_unique<FixedUpdate>())
        {
        }
        void define_objective() override { add_objective(std::make_unique<TrialDerivative>()); }
    };

    struct Updates : Updaters
    {
        void define_updater(const Params &p_params) override
        {
            add_geometry(std::make_unique<Update>(p_params.m_geometry->shared_interface<Body>("body")));
        }
    };

    struct Loss : ObjectiveFunction
    {
        Loss() : ObjectiveFunction({"inflate"}) {}
        Result objective_function(const States &, const DesignVariables &p_design) const override
        {
            return p_design.front().value().square().sum();
        }
    };

    struct Task : Controller
    {
        Task()
            : Controller("test", "outputs", std::make_unique<Model>(), std::make_unique<CpuSolver>(),
                         std::make_unique<Updates>(), std::make_unique<Loss>())
        {
        }
    };
}

/// Registration must reach the user overrides and bind the very same Part that was validated.
int main()
{
    const Task task;
    const morphopt::Controller &base = task;
    const auto &geometry = *base.m_params->m_geometry;
    const auto reference = morphopt::BspSurface::initialize_cylinder("ref", true, 4., 30., 1.);
    const auto &wall =
        dynamic_cast<const Wall &>(*geometry.shared_interface<Body>("body")->m_surfaceinterfaces.front());
    if (!reference->can_follow(wall) || !wall.can_follow(*reference) ||
        !wall.control_points().equal(reference->control_points()))
    {
        throw std::runtime_error("Derived and built-in splines must share control layout and follower semantics");
    }
    const auto &update = base.m_updater->m_updaters.at("body");
    if (&geometry.part_for_instance("tip") != geometry.shared_interface<Body>("body").get() ||
        update->target() != geometry.interface_ptr("body") || update->m_objective_name != "Trial_0" ||
        base.m_solver->devices("cuda:0") != std::vector<std::string>{"cpu"} ||
        base.m_solver->m_task_step_list != std::vector<std::vector<std::string>>{{"inflate"}})
    {
        throw std::runtime_error("Class-defined components were lost during task construction");
    }
}
