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

#include <assembly/assembly.h>
#include <assembly/loads/contact.h>

#include <limits>

namespace
{
    /// Check all load definitions and the task-to-solver parameter ordering.
    void check_loads()
    {
        using namespace morphopt;
        using std::make_unique;
        Params params;
        auto &geometry = params.m_geometry;
        geometry.add_part(
            std::make_shared<BoxPart>("body", "skin", 2., 2., 2., 1., 1,
                                      std::vector<Part::Instance>{{"left", {}, {}}, {"right", {3., 0., 0.}, {}}}));
        auto &fea = params.m_feamodel;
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
        using std::make_shared;
        const auto pressure = make_shared<torchfea::PressureParameters>(at::tensor(.5, at::kDouble));
        const auto anchor = make_shared<torchfea::SpringRpPointParameters>(
            at::tensor(30., at::kDouble), at::tensor(12., at::kDouble), at::tensor({2., 4., 7.}, at::kDouble));
        torchfea::WorkCondition step{
            "load",
            {{"pressure", pressure},
             {"gravity", make_shared<torchfea::BodyForceParameters>(at::tensor({0., 0., -1.}, at::kDouble))},
             {"force", make_shared<torchfea::ConcentrateForceParameters>(at::tensor({1., 2., 3.}, at::kDouble))},
             {"moment", make_shared<torchfea::MomentParameters>(at::tensor({4., 5., 6.}, at::kDouble))},
             {"pull",
              make_shared<torchfea::PenaltyDofParameters>(at::tensor(8., at::kDouble), at::tensor(.1, at::kDouble))},
             {"anchor", anchor},
             {"connector",
              make_shared<torchfea::SpringRpRpParameters>(at::tensor(10., at::kDouble), at::tensor(5., at::kDouble))}}};
        fea.add_step(std::move(step));
        fea.add_step({"unload", {}});
        fea.validate(geometry);
        auto definition = geometry.generate();
        fea.add_to_assembly(definition);
        const auto &work = fea.m_work_conditions.at("load");
        if (work.m_load_parameters.at("pressure") != pressure || work.m_load_parameters.at("anchor") != anchor)
        {
            throw std::runtime_error("Work condition rebuilt native parameters");
        }
        if (definition.get_boundaries().size() != 2 || definition.get_constraints().size() != 1 ||
            definition.get_reference_points().size() != 2 || definition.get_loads().size() != 11 ||
            work.m_name != "load" || work.m_load_parameters.size() != 11)
        {
            throw std::runtime_error("Incorrect assembly component count");
        }
        const auto &contact = dynamic_cast<const Contact &>(fea.interface("contact")).m_definition;
        if (contact != definition.get_loads().at("contact") || contact->m_instance_name2 != "right" ||
            contact->m_surface_name1 != "surface_xmax")
        {
            throw std::runtime_error("Incorrect contact pair");
        }

        auto next = geometry.generate();
        fea.add_to_assembly(next);
        if (next.get_loads() != definition.get_loads() || next.get_boundaries() != definition.get_boundaries() ||
            next.get_constraints() != definition.get_constraints() ||
            next.get_reference_points() != definition.get_reference_points())
        {
            throw std::runtime_error("Repeated assembly did not reuse the registered definitions");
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
        params.modify_assembly(design, next);
        if (definition.get_reference_points().at("a") != point.m_definition ||
            !point.m_definition->m_parameters.m_node.equal(at::tensor({0., 1., 1.}, at::kDouble)) ||
            !next.get_reference_points().at("a")->m_parameters.m_node.equal(moved))
        {
            throw std::runtime_error("Reference point binding leaked across assemblies");
        }
        const auto check = [&](const std::string &p_name, const std::vector<double> &p_values)
        {
            const auto &load = *work.m_load_parameters.at(p_name);
            if (load.get_type() != definition.get_loads().at(p_name)->get_type() ||
                !at::equal(load.m_values, at::tensor(p_values, at::kDouble)))
            {
                throw std::runtime_error("Incorrect step parameters for " + p_name);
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
        if (unload.m_load_parameters.at("force")->m_values.abs().sum().item<double>() != 0. ||
            unload.m_load_parameters.at("gravity")->m_values.abs().sum().item<double>() != 0. ||
            unload.m_load_parameters.at("pressure")->m_values.item<double>() != 0.)
        {
            throw std::runtime_error("Load amplitudes leaked into the next case");
        }
        for (const auto *name : {"contact", "self"})
        {
            if (unload.m_load_parameters.at(name) != work.m_load_parameters.at(name))
            {
                throw std::runtime_error("Fixed contact parameters were rebuilt for the next case");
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
        const auto reject = [&](torchfea::WorkCondition step)
        {
            try
            {
                fea.add_step(std::move(step));
            }
            catch (const std::invalid_argument &)
            {
                return;
            }
            throw std::runtime_error("Accepted an invalid work condition");
        };
        const auto point = at::tensor({1., 2., 3.}, at::kDouble);
        auto spring =
            std::make_shared<torchfea::SpringRpPointParameters>(at::tensor(2., at::kDouble), at::Tensor{}, point);
        reject({"load", {{"unknown", spring}}});
        reject({"load", {{"tip", spring}}});
        reject({"load", {{"anchor", nullptr}}});
        reject({"load", {{"anchor", std::make_shared<torchfea::PressureParameters>(at::tensor(1., at::kDouble))}}});
        reject(
            {"load",
             {{"anchor", std::make_shared<torchfea::SpringRpPointParameters>(
                             at::tensor(std::numeric_limits<double>::infinity(), at::kDouble), at::Tensor{}, point)}}});
        fea.add_step({"load", {{"anchor", spring}}});
        reject({"load", {}});
        if (fea.m_steps.size() != 1 || fea.m_work_conditions.at("load").m_load_parameters.at("anchor") != spring ||
            spring->get_rest_length().defined())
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
            fea.add_step({"load", {}});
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
        params.m_feamodel.add_component(std::make_unique<Pressure>("pressure", "left", "skin"));
        DesignVariables design;
        design.insert("feamodel/pressure", at::tensor({1.}, at::kDouble));
        torchfea::AssemblyDefinition assembly;
        try
        {
            params.modify_assembly(design, assembly);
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
