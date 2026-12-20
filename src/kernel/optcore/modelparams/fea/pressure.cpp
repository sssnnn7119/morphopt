#include "optcore/modelparams/fea/pressure.h"

#include "optcore/modelparams/geometry.h"
#include "utils/validation.h"

namespace morphopt
{
    using torchfea::api::LoadDefinition;
    using torchfea::api::LoadParameters;
    using torchfea::api::Tensor;

    Pressure::Pressure(std::string p_name, std::string p_instance_name, std::string p_surface_name)
        : FEAComponent(std::move(p_name), LoadDefinition::pressure(p_instance_name, p_surface_name), {}, {0.},
                       [](std::span<const double> p_values)
                       { return LoadParameters::pressure(Tensor::scalar(p_values[0])); })
    {
    }

    void Pressure::validate(const GeometryParams &p_geometry, const FEAParams &) const
    {
        const auto &part = p_geometry.part_for_instance(this->m_definition.get_pressure_instance_name());
        detail::require(part.m_surface_sets.contains(this->m_definition.get_pressure_surface_name()),
                        "Unknown surface for " + this->m_name);
    }
}
