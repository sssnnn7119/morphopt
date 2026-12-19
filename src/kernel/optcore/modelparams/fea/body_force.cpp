#include "optcore/modelparams/fea/body_force.h"

#include "optcore/modelparams/geometry.h"

#include <assembly/loads/body_force.h>

namespace morphopt
{
    BodyForce::BodyForce(std::string p_name, std::string p_instance_name, std::string p_element_name)
        : BaseFEAComponent(std::move(p_name), 3), m_instance_name(std::move(p_instance_name)),
          m_element_name(std::move(p_element_name))
    {
    }

    void BodyForce::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        (void)p_geometry.part_for_instance(this->m_instance_name);
    }

    void BodyForce::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::BodyForceDefinition(this->m_instance_name, this->m_element_name),
                                       this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> BodyForce::load_parameters(
        const std::vector<double> &p_values) const
    {
        const auto values = at::tensor(p_values, at::kDouble);
        return std::make_shared<torchfea::BodyForceParameters>(values);
    }
}
