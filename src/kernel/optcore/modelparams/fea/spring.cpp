#include "optcore/modelparams/fea/spring.h"

#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/feaparams.h"
#include "optcore/modelparams/geometry.h"
#include "utils/validation.h"

namespace morphopt
{
    using torchfea::api::LoadDefinition;
    using torchfea::api::LoadParameters;
    using torchfea::api::Tensor;

    SpringToGround::SpringToGround(std::string p_name, std::string p_rp_name)
        : FEAComponent(std::move(p_name), LoadDefinition::spring_rp_point(p_rp_name), {p_rp_name}, {0., 0., 0., 0., 0.},
                       [](std::span<const double> p_values)
                       {
                           auto length = Tensor::scalar(p_values[1]);
                           return LoadParameters::spring_rp_point(Tensor::scalar(p_values[0]), &length,
                                                                  Tensor(p_values.subspan(2), {3}));
                       })
    {
    }

    SpringBetweenRPs::SpringBetweenRPs(std::string p_name, std::string p_rp_name1, std::string p_rp_name2)
        : FEAComponent(std::move(p_name), LoadDefinition::spring_rp_rp(p_rp_name1, p_rp_name2),
                       {p_rp_name1, p_rp_name2}, {0., 0.},
                       [](std::span<const double> p_values)
                       {
                           auto length = Tensor::scalar(p_values[1]);
                           return LoadParameters::spring_rp_rp(Tensor::scalar(p_values[0]), &length);
                       })
    {
    }

    PenaltyDoF::PenaltyDoF(std::string p_name, std::string p_obj_name, int64_t p_s, std::string p_obj_type)
        : FEAComponent(
              std::move(p_name), LoadDefinition::penalty_dof(p_obj_name, p_s, p_obj_type.c_str()), {}, {0., 0.},
              [](std::span<const double> p_values)
              { return LoadParameters::penalty_dof(Tensor::scalar(p_values[0]), Tensor::scalar(p_values[1])); })
    {
        detail::require(p_s >= 0, "Negative degree of freedom for " + this->m_name);
        detail::require(p_obj_type == "rp" || p_obj_type == "instance" || p_obj_type == "auto",
                        "Invalid penalty target type for " + this->m_name);
    }

    void PenaltyDoF::validate(const GeometryParams &p_geometry, const FEAParams &p_fea) const
    {
        const auto name = this->m_definition.get_penalty_dof_obj_name();
        const auto type = this->m_definition.get_penalty_dof_obj_type();
        const bool reference = p_fea.has_interface<ReferencePoint>(name);
        if (type == "rp" || (type == "auto" && reference))
        {
            detail::require(reference && this->m_definition.get_penalty_dof_local_dof() < 6,
                            "Invalid reference point degree of freedom for " + this->m_name);
        }
        else
        {
            (void)p_geometry.part_for_instance(name);
        }
    }
}
