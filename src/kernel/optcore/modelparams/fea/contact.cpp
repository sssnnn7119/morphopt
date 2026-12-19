#include "optcore/modelparams/fea/contact.h"

#include <assembly/loads/contact_self.h>

namespace morphopt
{
    SelfContact::SelfContact(const Json &p_node, const GeometryParams &p_geometry)
        : BaseFEAComponent(p_node), m_instance_name(detail::text(p_node.at("params"), "instance_name")),
          m_surface_name(detail::text(p_node.at("params"), "surface_name"))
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
