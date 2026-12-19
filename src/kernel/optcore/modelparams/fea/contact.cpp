#include "optcore/modelparams/fea/contact.h"

#include "optcore/modelparams/geometry.h"

namespace morphopt
{
    Contact::Contact(std::string p_name, std::string p_instance_name1, std::string p_surface_name1,
                     std::string p_instance_name2, std::string p_surface_name2, double p_penalty_threshold_h,
                     double p_penalty_distance_f, double p_penalty_factor_f)
        : FEAComponent(std::move(p_name), {}, std::move(p_instance_name1), std::move(p_instance_name2),
                       std::move(p_surface_name1), std::move(p_surface_name2))
    {
        auto parameters = std::make_shared<torchfea::ContactParameters>();
        parameters->set_penalty_distance_f(at::scalar_tensor(p_penalty_distance_f, at::kDouble));
        parameters->set_penalty_factor_f(at::scalar_tensor(p_penalty_factor_f, at::kDouble));
        parameters->set_penalty_threshold_h(at::scalar_tensor(p_penalty_threshold_h, at::kDouble));
        this->m_default_parameters = std::move(parameters);
    }

    void Contact::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &first = p_geometry.part_for_instance(this->m_definition->m_instance_name1);
        const auto &second = p_geometry.part_for_instance(this->m_definition->m_instance_name2);
        detail::require(first.m_surface_sets.contains(this->m_definition->m_surface_name1) &&
                            second.m_surface_sets.contains(this->m_definition->m_surface_name2),
                        "Unknown surface for " + this->m_name);
    }

    SelfContact::SelfContact(std::string p_name, std::string p_instance_name, std::string p_surface_name,
                             double p_penalty_threshold_h)
        : FEAComponent(std::move(p_name), {}, std::move(p_instance_name), std::move(p_surface_name))
    {
        auto parameters = std::make_shared<torchfea::ContactSelfParameters>();
        parameters->set_penalty_threshold_h(at::scalar_tensor(p_penalty_threshold_h, at::kDouble));
        this->m_default_parameters = std::move(parameters);
    }

    void SelfContact::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &part = p_geometry.part_for_instance(this->m_definition->m_instance_name);
        detail::require(part.m_surface_sets.contains(this->m_definition->m_surface_name),
                        "Unknown surface for " + this->m_name);
    }
}
