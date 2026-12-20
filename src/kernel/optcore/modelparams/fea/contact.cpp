#include "optcore/modelparams/fea/contact.h"

#include "optcore/modelparams/geometry.h"
#include "utils/validation.h"

namespace morphopt
{
    using torchfea::api::LoadDefinition;
    using torchfea::api::LoadParameters;
    using torchfea::api::Tensor;

    Contact::Contact(std::string p_name, std::string p_instance_name1, std::string p_surface_name1,
                     std::string p_instance_name2, std::string p_surface_name2, double p_penalty_threshold_h,
                     double p_penalty_distance_f, double p_penalty_factor_f)
        : FEAComponent(std::move(p_name), LoadDefinition::contact(p_instance_name1, p_instance_name2, p_surface_name1,
                                                                  p_surface_name2, 1., 256))
    {
        this->m_default_parameters = LoadParameters::contact(
            Tensor::scalar(p_penalty_distance_f), Tensor::scalar(p_penalty_factor_f), Tensor::scalar(-.4),
            Tensor::scalar(-.85), Tensor::scalar(p_penalty_threshold_h), Tensor::scalar(.9));
    }

    void Contact::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &first = p_geometry.part_for_instance(this->m_definition.get_contact_instance_name1());
        const auto &second = p_geometry.part_for_instance(this->m_definition.get_contact_instance_name2());
        detail::require(first.m_surface_sets.contains(this->m_definition.get_contact_surface_name1()) &&
                            second.m_surface_sets.contains(this->m_definition.get_contact_surface_name2()),
                        "Unknown surface for " + this->m_name);
    }

    SelfContact::SelfContact(std::string p_name, std::string p_instance_name, std::string p_surface_name,
                             double p_penalty_threshold_h)
        : FEAComponent(std::move(p_name),
                       LoadDefinition::contact_self(p_instance_name, p_surface_name, .5, 1.5, 1.5, 1., 256))
    {
        this->m_default_parameters = LoadParameters::contact_self(
            Tensor::scalar(1e-5), Tensor::scalar(40.), Tensor::scalar(-.8), Tensor::scalar(-.85),
            Tensor::scalar(p_penalty_threshold_h), Tensor::scalar(.9));
    }

    void SelfContact::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &part = p_geometry.part_for_instance(this->m_definition.get_contact_self_instance_name());
        detail::require(part.m_surface_sets.contains(this->m_definition.get_contact_self_surface_name()),
                        "Unknown surface for " + this->m_name);
    }
}
