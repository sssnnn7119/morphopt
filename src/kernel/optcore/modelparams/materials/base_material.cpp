#include "optcore/modelparams/materials/base_material.h"

namespace morphopt
{
    BaseMaterial::BaseMaterial(std::string p_name, std::string p_part, MaterialModels::NeoHookeanLnJParams p_model,
                               double p_density)
        : BaseModelComponent(std::move(p_name)), m_part_name(std::move(p_part)), m_material_parameters(p_model),
          m_density(p_density)
    {
        detail::require(p_model.m_mu > 0 && p_model.m_kappa > 0 && p_density > 0, "Invalid material constants");
    }
}
