#include "optcore/modelparams/fea/body_force.h"

#include "optcore/modelparams/geometry.h"

namespace morphopt
{
    BodyForce::BodyForce(std::string p_name, std::string p_instance_name, std::string p_element_name)
        : FEAComponent(std::move(p_name), {0., 0., 0.}, std::move(p_instance_name), std::move(p_element_name))
    {
    }

    void BodyForce::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        (void)p_geometry.part_for_instance(this->m_definition->m_instance_name);
    }
}
