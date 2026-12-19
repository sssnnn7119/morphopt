#include "optcore/modelparams/fea/joint.h"

namespace morphopt
{
    SphericalJoint::SphericalJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2)
        : FEAComponent(std::move(p_name), {1., 0., 0., 0.}, std::move(p_rp_name1), std::move(p_rp_name2))
    {
    }

    SingleDoFJoint::SingleDoFJoint(std::string p_name, std::string p_rp_name1, std::string p_rp_name2)
        : FEAComponent(std::move(p_name), {1., 0., 0., 0., 0., 0., 0., 0., 0., 1.}, std::move(p_rp_name1),
                       std::move(p_rp_name2))
    {
    }
}
