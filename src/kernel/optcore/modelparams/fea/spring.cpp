#include "optcore/modelparams/fea/spring.h"

#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/feaparams.h"
#include "optcore/modelparams/geometry.h"

namespace morphopt
{
    SpringToGround::SpringToGround(std::string p_name, std::string p_rp_name)
        : FEAComponent(std::move(p_name), {0., 0., 0., 0., 0.}, std::move(p_rp_name))
    {
    }

    SpringBetweenRPs::SpringBetweenRPs(std::string p_name, std::string p_rp_name1, std::string p_rp_name2)
        : FEAComponent(std::move(p_name), {0., 0.}, std::move(p_rp_name1), std::move(p_rp_name2))
    {
    }

    PenaltyDoF::PenaltyDoF(std::string p_name, std::string p_obj_name, int64_t p_s, std::string p_obj_type)
        : FEAComponent(std::move(p_name), {0., 0.}, std::move(p_obj_name), p_s, std::move(p_obj_type))
    {
        const auto &target = *this->m_definition;
        detail::require(target.m_local_dof >= 0, "Negative degree of freedom for " + this->m_name);
        detail::require(target.m_obj_type == "rp" || target.m_obj_type == "instance" || target.m_obj_type == "auto",
                        "Invalid penalty target type for " + this->m_name);
    }

    void PenaltyDoF::validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const
    {
        const auto &target = *this->m_definition;
        const bool reference = p_fea.has_interface<ReferencePoint>(target.m_obj_name);
        if (target.m_obj_type == "rp" || (target.m_obj_type == "auto" && reference))
        {
            detail::require(reference && target.m_local_dof < 6,
                            "Invalid reference point degree of freedom for " + this->m_name);
        }
        else
        {
            (void)p_geometry.part_for_instance(target.m_obj_name);
        }
    }
}
