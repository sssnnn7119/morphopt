#include "optcore/modelparams/fea/body_force.h"
#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/contact.h"
#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/joint.h"
#include "optcore/modelparams/fea/point_load.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/fea/spring.h"
#include "optcore/modelparams/feaparams.h"
#include "optcore/modelparams/parts/box_part.h"

#include <assembly/loads/contact.h>

namespace
{
    /// Check all load definitions and the task-to-solver parameter ordering.
    void check_loads()
    {
        using namespace morphopt;
        using std::make_unique;
        GeometryParams geometry;
        geometry.add_part(
            std::make_shared<BoxPart>("body", "skin", 2., 2., 2., 1., 1,
                                      std::vector<Part::Instance>{{"left", {}, {}}, {"right", {3., 0., 0.}, {}}}));
        FEAParams fea;
        fea.add_component(make_unique<ReferencePoint>("a", std::array{0., 1., 1.}));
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
        fea.add_step("load", {{"pressure", {.5}},
                              {"gravity", {0., 0., -1.}},
                              {"force", {1., 2., 3.}},
                              {"moment", {4., 5., 6.}},
                              {"pull", {8., .1}},
                              {"anchor", {30., 12., 2., 4., 7.}},
                              {"connector", {10., 5.}}});
        fea.add_step("unload", {});
        fea.validate(geometry);
        auto model = fea.create_fea(geometry.generate());
        const auto &definition = model->get_definition();
        const auto work = fea.work_condition("load");
        if (definition.get_boundaries().size() != 2 || definition.get_constraints().size() != 1 ||
            definition.get_loads().size() != 11 || work.m_load_parameters.size() != 11)
        {
            throw std::runtime_error("Incorrect assembly component count");
        }
        const auto &contact = dynamic_cast<const torchfea::ContactDefinition &>(*definition.get_loads().at("contact"));
        if (contact.m_instance_name2 != "right" || contact.m_surface_name1 != "surface_xmax")
        {
            throw std::runtime_error("Incorrect contact pair");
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
        check("anchor", {30., 2., 4., 7., 12.});
        const auto &packed = work.m_load_parameters.at("anchor")->m_values;
        const auto columns = at::tensor(SpringToGround::m_jacobian_columns, at::kLong);
        const auto &amplitudes = fea.m_fea_steps_params.at("load").at("anchor");
        if (!packed.index_select(0, columns).equal(at::tensor(amplitudes, at::kDouble)))
        {
            throw std::runtime_error("Spring Jacobian columns do not match the task amplitudes");
        }
        check("connector", {10., 5.});
        check("ball", {1., 0., 0., 0.});
        check("hinge", {1., 0., 0., 0., 0., 0., 0., 0., 0., 1.});
        check("contact", {.01, 50., -.4, -.85, 2., .9});
        check("self", {1e-5, 40., -.8, -.85, 1.25, .9});
        if (fea.work_condition("unload").m_load_parameters.at("force")->m_values.abs().sum().item<double>() != 0.)
        {
            throw std::runtime_error("Load amplitudes leaked into the next case");
        }
    }

    /// Reject unbound endpoints even when a component with the given name exists.
    void check_reference()
    {
        morphopt::FEAParams fea;
        fea.add_component(std::make_unique<morphopt::ConcentratedForce>("force", "force"));
        fea.add_step("load", {});
        try
        {
            fea.validate({});
        }
        catch (const std::invalid_argument &)
        {
            return;
        }
        throw std::runtime_error("Accepted an invalid reference point");
    }
}

/// Check component registration and step translation independently of solving.
///
/// @return Zero on success.
int main()
{
    check_loads();
    check_reference();
    return 0;
}
