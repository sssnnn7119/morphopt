#include "optcore/modelparams/fea/base_component.h"

#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/feaparams.h"
#include "utils/validation.h"

namespace morphopt
{
    BaseFEAComponent::BaseFEAComponent(std::string p_name, std::vector<std::string> p_points,
                                       const std::vector<double> &p_defaults, LoadBuilder p_builder)
        : BaseModelComponent(std::move(p_name)), m_parameter_count(p_defaults.size()), m_points(std::move(p_points)),
          m_builder(p_builder)
    {
        if (!p_defaults.empty())
        {
            this->m_default_parameters = this->load_parameters(p_defaults);
        }
    }

    void BaseFEAComponent::validate(const GeometryParams &, const FEAParams &p_fea) const
    {
        for (const auto &point : this->m_points)
        {
            detail::require(p_fea.has_interface<ReferencePoint>(point), "Unknown reference point for " + this->m_name);
        }
    }

    torchfea::api::LoadParameters BaseFEAComponent::load_parameters(std::span<const double> p_values) const
    {
        detail::require(this->m_builder && p_values.size() == this->m_parameter_count,
                        "Invalid parameter count for " + this->m_name);
        return this->m_builder(p_values);
    }
}
