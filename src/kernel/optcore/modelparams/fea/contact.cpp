#include "optcore/modelparams/fea/contact.h"

#include <assembly/loads/contact_self.h>

namespace morphopt
{
    SelfContact::SelfContact(std::string p_name, std::string p_instance_name, std::string p_surface_name)
        : BaseFEAComponent(std::move(p_name)), m_instance_name(std::move(p_instance_name)),
          m_surface_name(std::move(p_surface_name))
    {
    }

    void SelfContact::validate(const GeometryParams &p_geometry) const
    {
        const auto &part = p_geometry.part_for_instance(this->m_instance_name);
        detail::require(part.m_surface_sets.contains(this->m_surface_name), "Unknown surface for " + this->m_name);
    }

    void SelfContact::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::ContactSelfDefinition(this->m_instance_name, this->m_surface_name),
                                       this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> SelfContact::load_parameters(const std::vector<double> &) const
    {
        return std::make_shared<torchfea::ContactSelfParameters>();
    }
}
