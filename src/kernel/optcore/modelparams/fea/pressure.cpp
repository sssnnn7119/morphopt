#include "optcore/modelparams/fea/pressure.h"

#include <assembly/loads/pressure.h>

namespace morphopt
{
    Pressure::Pressure(std::string p_name, std::string p_instance_name, std::string p_surface_name)
        : BaseFEAComponent(std::move(p_name), 1), m_instance_name(std::move(p_instance_name)),
          m_surface_name(std::move(p_surface_name))
    {
    }

    void Pressure::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &part = p_geometry.part_for_instance(this->m_instance_name);
        detail::require(part.m_surface_sets.contains(this->m_surface_name), "Unknown surface for " + this->m_name);
    }

    void Pressure::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::PressureDefinition(this->m_instance_name, this->m_surface_name),
                                       this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> Pressure::load_parameters(const std::vector<double> &p_values) const
    {
        return std::make_shared<torchfea::PressureParameters>(at::scalar_tensor(p_values.at(0), at::kDouble));
    }
}
