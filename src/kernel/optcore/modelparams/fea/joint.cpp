#include "optcore/modelparams/fea/joint.h"

namespace morphopt
{
    using torchfea::api::LoadDefinition;
    using torchfea::api::LoadParameters;
    using torchfea::api::Tensor;

    SphericalJoint::SphericalJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2)
        : FEAComponent(std::move(p_name), LoadDefinition::spherical_joint(p_rp_name1, p_rp_name2),
                       {p_rp_name1, p_rp_name2}, {1., 0., 0., 0.},
                       [](std::span<const double> p_values)
                       {
                           return LoadParameters::spherical_joint(Tensor::scalar(p_values[0]),
                                                                  Tensor(p_values.subspan(1), {3}));
                       })
    {
    }

    SingleDoFJoint::SingleDoFJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2)
        : FEAComponent(std::move(p_name), LoadDefinition::single_dof_joint(p_rp_name1, p_rp_name2),
                       {p_rp_name1, p_rp_name2}, {1., 0., 0., 0., 0., 0., 0., 0., 0., 1.},
                       [](std::span<const double> p_values)
                       {
                           return LoadParameters::single_dof_joint(Tensor::scalar(p_values[0]),
                                                                   Tensor(p_values.subspan(1, 3), {3}),
                                                                   Tensor(p_values.subspan(4), {6}));
                       })
    {
    }
}
