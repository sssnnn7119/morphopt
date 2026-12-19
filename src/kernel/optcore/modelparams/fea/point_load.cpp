#include "optcore/modelparams/fea/point_load.h"

#include <assembly/loads/concentrate_force.h>
#include <assembly/loads/moment.h>

namespace morphopt
{
    ConcentratedForce::ConcentratedForce(std::string p_name, std::string p_rp_name)
        : ReferencePointComponent(std::move(p_name), std::move(p_rp_name), 3)
    {
    }

    void ConcentratedForce::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::ConcentrateForceDefinition(this->m_rp_name), this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> ConcentratedForce::load_parameters(
        const std::vector<double> &p_values) const
    {
        const auto values = at::tensor(p_values, at::kDouble);
        return std::make_shared<torchfea::ConcentrateForceParameters>(values);
    }

    ConcentratedMoment::ConcentratedMoment(std::string p_name, std::string p_rp_name)
        : ReferencePointComponent(std::move(p_name), std::move(p_rp_name), 3)
    {
    }

    void ConcentratedMoment::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::MomentDefinition(this->m_rp_name), this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> ConcentratedMoment::load_parameters(
        const std::vector<double> &p_values) const
    {
        const auto values = at::tensor(p_values, at::kDouble);
        return std::make_shared<torchfea::MomentParameters>(values);
    }
}
