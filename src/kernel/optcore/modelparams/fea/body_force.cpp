#include "optcore/modelparams/fea/body_force.h"

#include "optcore/modelparams/geometry.h"

namespace morphopt
{
    using torchfea::api::LoadDefinition;
    using torchfea::api::LoadParameters;
    using torchfea::api::Tensor;

    BodyForce::BodyForce(std::string p_name, std::string p_instance_name, std::string p_element_name)
        : FEAComponent(std::move(p_name), LoadDefinition::body_force(p_instance_name, p_element_name), {}, {0., 0., 0.},
                       [](std::span<const double> p_values)
                       { return LoadParameters::body_force(Tensor(p_values, {3})); })
    {
    }

    void BodyForce::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        (void)p_geometry.part_for_instance(this->m_definition.get_body_force_instance_name());
    }
}
