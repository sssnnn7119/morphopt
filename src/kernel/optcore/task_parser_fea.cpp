#include "optcore/task_parser.h"

#include "optcore/modelparams/fea/body_force.h"
#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/contact.h"
#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/joint.h"
#include "optcore/modelparams/fea/point_load.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/fea/spring.h"

namespace morphopt
{
    std::unique_ptr<BaseFEAComponent> TaskParser::parse_component(const Json &p_node)
    {
        using detail::require;
        require(text(p_node, "kind") == "fea_component", "Expected FEA component");
        const auto name = text(p_node, "name");
        const auto &params = p_node.at("params");
        const auto type = text(params, "type");
        if (type == "ReferencePoint")
        {
            return std::make_unique<ReferencePoint>(name, xyz(params, "rp_location"),
                                                    params.value("sensitivity", false));
        }
        if (type == "Pressure")
        {
            return std::make_unique<Pressure>(name, text(params, "instance_name"), text(params, "surface_name"));
        }
        if (type == "ContactSelf")
        {
            return std::make_unique<SelfContact>(name, text(params, "instance_name"), text(params, "surface_name"),
                                                 params.value("penalty_threshold_h", 1.5));
        }
        if (type == "Contact")
        {
            return std::make_unique<Contact>(
                name, text(params, "instance_name1"), text(params, "surface_name1"), text(params, "instance_name2"),
                text(params, "surface_name2"), params.value("penalty_threshold_h", 3.),
                params.value("penalty_distance_f", 1e-5), params.value("penalty_factor_f", 40.));
        }
        if (type == "Couple")
        {
            return std::make_unique<Couple>(name, text(params, "instance_name"), text(params, "set_nodes_name"),
                                            text(params, "rp_name"));
        }
        if (type == "BoundaryCondition" || type == "BoundaryConditionRP")
        {
            const auto dofs = params.value("index_dof", Json{0, 1, 2});
            require(dofs.is_array(), "Expected index_dof array");
            for (const auto &dof : dofs)
            {
                require(dof.is_number_integer(), "Expected integer index_dof");
            }
            if (type == "BoundaryConditionRP")
            {
                return std::make_unique<ReferencePointBoundaryCondition>(name, text(params, "rp_name"),
                                                                         dofs.get<std::vector<int64_t>>());
            }
            return std::make_unique<BoundaryCondition>(
                name, text(params, "instance_name"), text(params, "set_nodes_name"), dofs.get<std::vector<int64_t>>());
        }
        if (type == "ConcentratedForce")
        {
            return std::make_unique<ConcentratedForce>(name, text(params, "rp_name"));
        }
        if (type == "ConcentratedMoment")
        {
            return std::make_unique<ConcentratedMoment>(name, text(params, "rp_name"));
        }
        if (type == "Bodyforce")
        {
            return std::make_unique<BodyForce>(name, text(params, "instance_name"), text(params, "element_name"));
        }
        if (type == "SpringToGround")
        {
            return std::make_unique<SpringToGround>(name, text(params, "rp_name"));
        }
        if (type == "SpringBetweenRPs")
        {
            return std::make_unique<SpringBetweenRPs>(name, text(params, "rp_name1"), text(params, "rp_name2"));
        }
        if (type == "SphericalJoint")
        {
            return std::make_unique<SphericalJoint>(name, text(params, "rp_name1"), text(params, "rp_name2"));
        }
        if (type == "SingleDoFJoint")
        {
            return std::make_unique<SingleDoFJoint>(name, text(params, "rp_name1"), text(params, "rp_name2"));
        }
        if (type == "PenaltyDoF")
        {
            require(params.at("s").is_number_integer(), "Expected integer degree of freedom");
            return std::make_unique<PenaltyDoF>(name, text(params, "obj_name"), params.at("s").get<int64_t>(),
                                                params.value("obj_type", "auto"));
        }
        throw std::invalid_argument("Unsupported FEA component: " + type);
    }
}
