#include "optcore/modelparams/fea/point_load.h"

namespace morphopt
{
    using torchfea::api::LoadDefinition;
    using torchfea::api::LoadParameters;
    using torchfea::api::Tensor;

    ConcentratedForce::ConcentratedForce(std::string p_name, std::string p_rp_name)
        : FEAComponent(std::move(p_name), LoadDefinition::concentrate_force(p_rp_name), {p_rp_name}, {0., 0., 0.},
                       [](std::span<const double> p_values)
                       { return LoadParameters::concentrate_force(Tensor(p_values, {3})); })
    {
    }

    ConcentratedMoment::ConcentratedMoment(std::string p_name, std::string p_rp_name)
        : FEAComponent(std::move(p_name), LoadDefinition::moment(p_rp_name), {p_rp_name}, {0., 0., 0.},
                       [](std::span<const double> p_values) { return LoadParameters::moment(Tensor(p_values, {3})); })
    {
    }
}
