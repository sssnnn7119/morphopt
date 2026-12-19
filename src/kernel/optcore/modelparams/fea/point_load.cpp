#include "optcore/modelparams/fea/point_load.h"

namespace morphopt
{
    ConcentratedForce::ConcentratedForce(std::string p_name, std::string p_rp_name)
        : FEAComponent(std::move(p_name), {0., 0., 0.}, std::move(p_rp_name))
    {
    }

    ConcentratedMoment::ConcentratedMoment(std::string p_name, std::string p_rp_name)
        : FEAComponent(std::move(p_name), {0., 0., 0.}, std::move(p_rp_name))
    {
    }
}
