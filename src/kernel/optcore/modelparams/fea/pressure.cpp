#include "optcore/modelparams/fea/pressure.h"

#include "optcore/modelparams/geometry.h"

namespace morphopt
{
    Pressure::Pressure(std::string p_name, std::string p_instance_name, std::string p_surface_name)
        : FEAComponent(std::move(p_name), {0.}, std::move(p_instance_name), std::move(p_surface_name))
    {
    }

    void Pressure::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &part = p_geometry.part_for_instance(this->m_definition->m_instance_name);
        detail::require(part.m_surface_sets.contains(this->m_definition->m_surface_name),
                        "Unknown surface for " + this->m_name);
    }
}
