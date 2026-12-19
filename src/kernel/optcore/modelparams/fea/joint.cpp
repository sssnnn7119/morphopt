#include "optcore/modelparams/fea/joint.h"

#include <assembly/loads/spherical_joint.h>
#include <assembly/loads/single_dof_joint.h>

namespace morphopt
{
    SphericalJoint::SphericalJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2)
        : ReferencePointPair(std::move(p_name), std::move(p_rp_name1), std::move(p_rp_name2), {1., 0., 0., 0.})
    {
    }

    void SphericalJoint::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::SphericalJointDefinition(this->m_rp_name1, this->m_rp_name2),
                                       this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> SphericalJoint::load_parameters(
        const std::vector<double> &p_values) const
    {
        const auto values = at::tensor(p_values, at::kDouble);
        return std::make_shared<torchfea::SphericalJointParameters>(values[0], values.slice(0, 1, 4));
    }

    SingleDoFJoint::SingleDoFJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2)
        : ReferencePointPair(std::move(p_name), std::move(p_rp_name1), std::move(p_rp_name2),
                             {1., 0., 0., 0., 0., 0., 0., 0., 0., 1.})
    {
    }

    void SingleDoFJoint::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::SingleDoFJointDefinition(this->m_rp_name1, this->m_rp_name2),
                                       this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> SingleDoFJoint::load_parameters(
        const std::vector<double> &p_values) const
    {
        const auto values = at::tensor(p_values, at::kDouble);
        return std::make_shared<torchfea::SingleDoFJointParameters>(values[0], values.slice(0, 1, 4),
                                                                    values.slice(0, 4, 10));
    }
}
