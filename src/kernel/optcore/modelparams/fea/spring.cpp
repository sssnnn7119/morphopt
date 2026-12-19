#include "optcore/modelparams/fea/spring.h"

#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/feaparams.h"
#include "optcore/modelparams/geometry.h"

#include <assembly/loads/spring_rp_point.h>
#include <assembly/loads/spring_rp_rp.h>
#include <assembly/loads/penalty_dof.h>

namespace morphopt
{
    SpringToGround::SpringToGround(std::string p_name, std::string p_rp_name)
        : ReferencePointComponent(std::move(p_name), std::move(p_rp_name), 5)
    {
    }

    void SpringToGround::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::SpringRpPointDefinition(this->m_rp_name), this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> SpringToGround::load_parameters(
        const std::vector<double> &p_values) const
    {
        const auto values = at::tensor(p_values, at::kDouble);
        return std::make_shared<torchfea::SpringRpPointParameters>(values[0], values.slice(0, 2, 5), values[1]);
    }

    SpringBetweenRPs::SpringBetweenRPs(std::string p_name, std::string p_rp_name1, std::string p_rp_name2)
        : ReferencePointPair(std::move(p_name), std::move(p_rp_name1), std::move(p_rp_name2), {0., 0.})
    {
    }

    void SpringBetweenRPs::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::SpringRpRpDefinition(this->m_rp_name1, this->m_rp_name2),
                                       this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> SpringBetweenRPs::load_parameters(
        const std::vector<double> &p_values) const
    {
        const auto values = at::tensor(p_values, at::kDouble);
        return std::make_shared<torchfea::SpringRpRpParameters>(values[0], values[1]);
    }

    PenaltyDoF::PenaltyDoF(std::string p_name, std::string p_obj_name, int64_t p_s, std::string p_obj_type)
        : BaseFEAComponent(std::move(p_name), 2), m_obj_name(std::move(p_obj_name)), m_s(p_s),
          m_obj_type(std::move(p_obj_type))
    {
        detail::require(this->m_s >= 0, "Negative degree of freedom for " + this->m_name);
        detail::require(this->m_obj_type == "rp" || this->m_obj_type == "instance" || this->m_obj_type == "auto",
                        "Invalid penalty target type for " + this->m_name);
    }

    void PenaltyDoF::validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const
    {
        const bool reference = p_fea.has_interface<ReferencePoint>(this->m_obj_name);
        if (this->m_obj_type == "rp" || (this->m_obj_type == "auto" && reference))
        {
            detail::require(reference && this->m_s < 6,
                            "Invalid reference point degree of freedom for " + this->m_name);
        }
        else
        {
            (void)p_geometry.part_for_instance(this->m_obj_name);
        }
    }

    void PenaltyDoF::modify_fea(torchfea::FEAController &p_fe) const
    {
        p_fe.get_definition().add_load(torchfea::PenaltyDofDefinition(this->m_obj_name, this->m_s, this->m_obj_type),
                                       this->m_name);
    }

    std::shared_ptr<const torchfea::LoadParameters> PenaltyDoF::load_parameters(
        const std::vector<double> &p_values) const
    {
        const auto values = at::tensor(p_values, at::kDouble);
        return std::make_shared<torchfea::PenaltyDofParameters>(values[0], values[1]);
    }
}
