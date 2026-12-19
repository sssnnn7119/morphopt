#include "optcore/modelparams/materials/base_material.h"

namespace morphopt
{
    BaseMaterial::BaseMaterial(const Json &p_node) : BaseModelComponent(p_node)
    {
        using namespace detail;
        const auto &params = p_node.at("params");
        this->m_part_name = text(params, "part_name");
        this->m_elementname = params.value("elementname", "");
        require(text(params, "material_model") == "NeoHookeanLnJ", "Unsupported material model: " + this->m_name);
        this->m_material_parameters = {positive(params, "mu"), positive(params, "kappa")};
        this->m_density = positive(params, "density");
    }
}
