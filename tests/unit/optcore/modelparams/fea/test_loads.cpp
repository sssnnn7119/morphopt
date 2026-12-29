#include "optcore/modelparams/fea/body_force.h"
#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/contact.h"
#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/joint.h"
#include "optcore/modelparams/fea/point_load.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/fea/spring.h"
#include "optcore/modelparams/params.h"
#include "optcore/modelparams/parts/box_part.h"
#include "utils/tensor.h"

#include <ATen/ops/tensor.h>
#include <torchfea.hpp>

#include <limits>

namespace
{
    using torchfea::api::LoadParameters;
    using torchfea::api::Tensor;
    using torchfea::api::WorkCondition;

    /// Check all load definitions and the task-to-solver parameter ordering.
    void check_loads()
    {
        using namespace morphopt;
        using std::make_unique;
        Params params;
        auto &geometry = *params.m_geometry;
        geometry.add_part(
            std::make_shared<BoxPart>("body", "skin", 2., 2., 2., 1., 1,
                                      std::vector<Part::Instance>{{"left", {}, {}}, {"right", {3., 0., 0.}, {}}}));
        auto &fea = *params.m_feamodel;
        fea.add_component(make_unique<ReferencePoint>("a", std::array{0., 1., 1.}, true));
        fea.add_component(make_unique<ReferencePoint>("b", std::array{5., 1., 1.}));
        fea.add_component(make_unique<Couple>("coupling", "left", "nodes_xmin", "a"));
        fea.add_component(make_unique<BoundaryCondition>("base", "right", "nodes_xmax"));
        fea.add_component(
            make_unique<ReferencePointBoundaryCondition>("guide", "a", std::vector<int64_t>{1, 2, 3, 4, 5}));
        fea.add_component(make_unique<Pressure>("pressure", "left", "surface_ymin"));
        fea.add_component(make_unique<BodyForce>("gravity", "right", "C3D8"));
        fea.add_component(make_unique<ConcentratedForce>("force", "a"));
        fea.add_component(make_unique<ConcentratedMoment>("moment", "a"));
        fea.add_component(make_unique<PenaltyDoF>("pull", "a", 0, "rp"));
        fea.add_component(make_unique<SpringToGround>("anchor", "a"));
        fea.add_component(make_unique<SpringBetweenRPs>("connector", "a", "b"));
        fea.add_component(make_unique<SphericalJoint>("ball", "a", "b"));
        fea.add_component(make_unique<SingleDoFJoint>("hinge", "a", "b"));
        fea.add_component(
            make_unique<Contact>("contact", "left", "surface_xmax", "right", "surface_xmin", 2., .01, 50.));
        fea.add_component(make_unique<SelfContact>("self", "left", "skin", 1.25));
        const auto length = Tensor::scalar(12.);
        const auto rest = Tensor::scalar(5.);
        WorkCondition step("load");
        step.set_load_parameters("pressure", LoadParameters::pressure(Tensor::scalar(.5)));
        step.set_load_parameters("gravity", LoadParameters::body_force(Tensor({0., 0., -1.}, {3})));
        step.set_load_parameters("force", LoadParameters::concentrate_force(Tensor({1., 2., 3.}, {3})));
        step.set_load_parameters("moment", LoadParameters::moment(Tensor({4., 5., 6.}, {3})));
        step.set_load_parameters("pull", LoadParameters::penalty_dof(Tensor::scalar(8.), Tensor::scalar(.1)));
        step.set_load_parameters(
            "anchor", LoadParameters::spring_rp_point(Tensor::scalar(30.), &length, Tensor({2., 4., 7.}, {3})));
        step.set_load_parameters("connector", LoadParameters::spring_rp_rp(Tensor::scalar(10.), &rest));
        fea.add_step(std::move(step));
        fea.add_step(WorkCondition("unload"));
        fea.validate(geometry);
        const auto definition = fea.add_to_assembly(geometry.generate());
        const auto &work = fea.m_work_conditions.at("load");
        if (definition.get_boundary_count() != 2 || definition.get_constraint_count() != 1 ||
            definition.get_reference_point_count() != 2 || definition.get_load_count() != 11 ||
            work.get_name() != "load" || work.get_load_count() != 11)
        {
            throw std::runtime_error("Incorrect assembly component count");
        }
        const auto contact = definition.get_load("contact");
        if (contact.get_contact_instance_name2() != "right" || contact.get_contact_surface_name1() != "surface_xmax")
        {
            throw std::runtime_error("Incorrect contact pair");
        }

        auto next = fea.add_to_assembly(geometry.generate());
        if (next.get_model_hash() != definition.get_model_hash())
        {
            throw std::runtime_error("Repeated assembly changed the registered definitions");
        }
        // Rebinding the adjoint's reference point must leave the solved definition intact.
        const auto &point = dynamic_cast<const ReferencePoint &>(fea.interface("a"));
        auto design = params.obtain_design_sensitivity_vars();
        if (design.size() != 1 || !design.contains("feamodel/a"))
        {
            throw std::runtime_error("Unexpected design variables for fixed components or inactive reference points");
        }
        auto &moved = design["feamodel/a"];
        moved.add_(1.);
        next = params.modify_assembly(design, std::move(next));
        if (!to_aten(definition.get_reference_point("a").get_node()).equal(at::tensor({0., 1., 1.}, at::kDouble)) ||
            !to_aten(point.m_definition.get_node()).equal(at::tensor({0., 1., 1.}, at::kDouble)) ||
            !to_aten(next.get_reference_point("a").get_node()).equal(moved))
        {
            throw std::runtime_error("Reference point binding leaked across assemblies");
        }
        const auto check = [&](const std::string &p_name, const std::vector<double> &p_values)
        {
            const auto load = work.get_load_parameters(p_name);
            const auto expected = at::tensor(p_values, at::kDouble);
            if (load.get_type() != definition.get_load(p_name).get_type() ||
                !load_parameter_values(load).equal(expected))
            {
                throw std::runtime_error("Incorrect step parameters for " + p_name);
            }
            const auto &component = fea.interface(p_name);
            if (component.m_parameter_count &&
                !load_parameter_values(component.load_parameters(p_values)).equal(expected))
            {
                throw std::runtime_error("Incorrect task parameter order for " + p_name);
            }
        };
        check("pressure", {.5});
        check("gravity", {0., 0., -1.});
        check("force", {1., 2., 3.});
        check("moment", {4., 5., 6.});
        check("pull", {8., .1});
        check("anchor", {30., 12., 2., 4., 7.});
        check("connector", {10., 5.});
        check("ball", {1., 0., 0., 0.});
        check("hinge", {1., 0., 0., 0., 0., 0., 0., 0., 0., 1.});
        check("contact", {.01, 50., -.4, -.85, 2., .9});
        check("self", {1e-5, 40., -.8, -.85, 1.25, .9});
        const auto &unload = fea.m_work_conditions.at("unload");
        for (const auto *name : {"force", "gravity", "pressure"})
        {
            if (load_parameter_values(unload.get_load_parameters(name)).abs().sum().item<double>() != 0.)
            {
                throw std::runtime_error("Load amplitudes leaked into the next case");
            }
        }
        for (const auto *name : {"contact", "self"})
        {
            if (!load_parameter_values(unload.get_load_parameters(name))
                     .equal(load_parameter_values(work.get_load_parameters(name))))
            {
                throw std::runtime_error("Fixed contact parameters changed between cases");
            }
        }
    }

    /// Reject invalid native parameters without registering a partial step.
    void check_work_conditions()
    {
        using namespace morphopt;
        FEAParams fea;
        fea.add_component(std::make_unique<ReferencePoint>("tip", std::array{0., 0., 0.}));
        fea.add_component(std::make_unique<SpringToGround>("anchor", "tip"));
        const auto reject = [&](WorkCondition p_step)
        {
            try
            {
                fea.add_step(std::move(p_step));
            }
            catch (const std::invalid_argument &)
            {
                return;
            }
            throw std::runtime_error("Accepted an invalid work condition");
        };
        const auto make_step = [](const std::string &p_name, const LoadParameters &p_load)
        {
            WorkCondition step("load");
            step.set_load_parameters(p_name, p_load);
            return step;
        };
        const Tensor point({1., 2., 3.}, {3});
        const auto spring = LoadParameters::spring_rp_point(Tensor::scalar(2.), nullptr, point);
        reject(make_step("unknown", spring));
        reject(make_step("tip", spring));
        reject(make_step("anchor", LoadParameters::pressure(Tensor::scalar(1.))));
        reject(make_step("anchor", LoadParameters::spring_rp_point(
                                       Tensor::scalar(std::numeric_limits<double>::infinity()), nullptr, point)));
        fea.add_step(make_step("anchor", spring));
        reject(WorkCondition("load"));
        const auto anchor = fea.m_work_conditions.at("load").get_load_parameters("anchor");
        if (fea.m_steps.size() != 1 || anchor.get_spring_rp_point_rest_length() ||
            !load_parameter_values(anchor).equal(at::tensor({2., 1., 2., 3.}, at::kDouble)))
        {
            throw std::runtime_error("Work condition changed the optional spring rest length");
        }
    }

    /// Reject unbound endpoints even when a component with the given name exists.
    void check_reference()
    {
        using namespace morphopt;
        auto reject = [](std::unique_ptr<BaseFEAComponent> p_load)
        {
            FEAParams fea;
            fea.add_component(std::move(p_load));
            fea.add_component(std::make_unique<ReferencePoint>("a", std::array{0., 0., 0.}));
            fea.add_step(WorkCondition("load"));
            try
            {
                fea.validate({});
            }
            catch (const std::invalid_argument &)
            {
                return;
            }
            throw std::runtime_error("Accepted an invalid reference point");
        };
        reject(std::make_unique<ConcentratedForce>("force", "force"));
        reject(std::make_unique<SpringBetweenRPs>("spring", "a", "missing"));
        reject(std::make_unique<SphericalJoint>("joint", "missing", "a"));
    }

    /// Fixed loads cannot bind a design tensor, even when the name exists.
    void check_fixed_load()
    {
        using namespace morphopt;
        Params params;
        params.m_feamodel->add_component(std::make_unique<Pressure>("pressure", "left", "skin"));
        DesignVariables design;
        design.insert("feamodel/pressure", at::tensor({1.}, at::kDouble));
        try
        {
            (void)params.modify_assembly(design, {});
        }
        catch (const std::invalid_argument &)
        {
            return;
        }
        throw std::runtime_error("Accepted a design variable for a fixed pressure");
    }
}

/// Check component registration and step translation independently of solving.
///
/// @return Zero on success.
int main()
{
    check_loads();
    check_work_conditions();
    check_reference();
    check_fixed_load();
    return 0;
}
