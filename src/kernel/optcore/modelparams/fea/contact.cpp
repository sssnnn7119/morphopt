#include "optcore/modelparams/fea/contact.h"

#include <assembly/loads/contact.h>
#include <assembly/loads/contact_self.h>

namespace morphopt
{
    Contact::Contact(std::string p_name, std::string p_instance_name1, std::string p_surface_name1,
                     std::string p_instance_name2, std::string p_surface_name2, double p_penalty_threshold_h,
                     double p_penalty_distance_f, double p_penalty_factor_f)
        : BaseFEAComponent(std::move(p_name)), m_instance_name1(std::move(p_instance_name1)),
          m_surface_name1(std::move(p_surface_name1)), m_instance_name2(std::move(p_instance_name2)),
          m_surface_name2(std::move(p_surface_name2)), m_penalty_threshold_h(p_penalty_threshold_h),
          m_penalty_distance_f(p_penalty_distance_f), m_penalty_factor_f(p_penalty_factor_f)
    {
    }

    void Contact::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &first = p_geometry.part_for_instance(this->m_instance_name1);
        const auto &second = p_geometry.part_for_instance(this->m_instance_name2);
        detail::require(first.m_surface_sets.contains(this->m_surface_name1) &&
                            second.m_surface_sets.contains(this->m_surface_name2),
                        "Unknown surface for " + this->m_name);
    }

    void Contact::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::ContactDefinition(this->m_instance_name1, this->m_instance_name2,
                                                                   this->m_surface_name1, this->m_surface_name2),
                                       this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> Contact::load_parameters(const std::vector<double> &) const
    {
        const auto values = at::tensor(
            {this->m_penalty_distance_f, this->m_penalty_factor_f, -.4, -.85, this->m_penalty_threshold_h, .9},
            at::kDouble);
        return std::make_shared<torchfea::ContactParameters>(values[0], values[1], values[2], values[3], values[4],
                                                             values[5]);
    }

    SelfContact::SelfContact(std::string p_name, std::string p_instance_name, std::string p_surface_name,
                             double p_penalty_threshold_h)
        : BaseFEAComponent(std::move(p_name)), m_instance_name(std::move(p_instance_name)),
          m_surface_name(std::move(p_surface_name)), m_penalty_threshold_h(p_penalty_threshold_h)
    {
    }

    void SelfContact::validate(const GeometryParams &p_geometry, const FEAParams &) const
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
        const auto values = at::tensor({1e-5, 40., -.8, -.85, this->m_penalty_threshold_h, .9}, at::kDouble);
        return std::make_shared<torchfea::ContactSelfParameters>(values[0], values[1], values[2], values[3], values[4],
                                                                 values[5]);
    }
}
