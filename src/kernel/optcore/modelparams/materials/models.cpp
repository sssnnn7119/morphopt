#include "optcore/modelparams/materials/models.h"

#include "utils/tensor.h"
#include "utils/validation.h"

#include <ATen/ATen.h>

namespace morphopt
{
    at::Tensor MaterialModels::parameters(const MaterialParameters &p_model)
    {
        return std::visit(
            []<typename Model>(const Model &p)
            {
                if constexpr (std::is_same_v<Model, LinearElasticParams>)
                {
                    return at::tensor({p.m_E, p.m_nu}, at::kDouble);
                }
                else if constexpr (std::is_same_v<Model, NeoHookeanParams> ||
                                   std::is_same_v<Model, NeoHookeanLnJParams>)
                {
                    return at::tensor({p.m_mu, p.m_kappa}, at::kDouble);
                }
                else if constexpr (std::is_same_v<Model, MooneyRivlinParams>)
                {
                    return at::tensor({p.m_c10, p.m_c01, p.m_kappa}, at::kDouble);
                }
                else if constexpr (std::is_same_v<Model, YeohParams>)
                {
                    return at::tensor({p.m_c1, p.m_c2, p.m_c3, p.m_kappa}, at::kDouble);
                }
                else if constexpr (std::is_same_v<Model, GentParams>)
                {
                    return at::tensor({p.m_mu, p.m_Jm, p.m_kappa}, at::kDouble);
                }
                else if constexpr (std::is_same_v<Model, ArrudaBoyceParams>)
                {
                    return at::tensor({p.m_mu, p.m_N, p.m_kappa}, at::kDouble);
                }
                else
                {
                    detail::require(!p.m_mu.empty() && p.m_mu.size() == p.m_alpha.size(),
                                    "Ogden requires one modulus per exponent");
                    auto values = p.m_mu;
                    values.insert(values.end(), p.m_alpha.begin(), p.m_alpha.end());
                    values.push_back(p.m_kappa);
                    return at::tensor(values, at::kDouble);
                }
            },
            p_model);
    }

    torchfea::api::MaterialDefinition MaterialModels::create_material(const MaterialParameters &p_model,
                                                                      const at::Tensor &p_design)
    {
        const auto x = p_design.defined() ? p_design : parameters(p_model);
        return std::visit(
            [&]<typename Model>(const Model &p) -> torchfea::api::MaterialDefinition
            {
                using torchfea::api::MaterialDefinition;
                if constexpr (std::is_same_v<Model, LinearElasticParams>)
                {
                    return MaterialDefinition::linear_elastic(to_torchfea(x[0]), to_torchfea(x[1]));
                }
                else if constexpr (std::is_same_v<Model, NeoHookeanParams>)
                {
                    return MaterialDefinition::neo_hookean(to_torchfea(x[0]), to_torchfea(x[1]));
                }
                else if constexpr (std::is_same_v<Model, NeoHookeanLnJParams>)
                {
                    return MaterialDefinition::neo_hookean_lnj(to_torchfea(x[0]), to_torchfea(x[1]));
                }
                else if constexpr (std::is_same_v<Model, MooneyRivlinParams>)
                {
                    return MaterialDefinition::mooney_rivlin(to_torchfea(x[0]), to_torchfea(x[1]), to_torchfea(x[2]));
                }
                else if constexpr (std::is_same_v<Model, YeohParams>)
                {
                    return MaterialDefinition::yeoh(to_torchfea(x[0]), to_torchfea(x[1]), to_torchfea(x[2]),
                                                    to_torchfea(x[3]));
                }
                else if constexpr (std::is_same_v<Model, GentParams>)
                {
                    return MaterialDefinition::gent(to_torchfea(x[0]), to_torchfea(x[1]), to_torchfea(x[2]));
                }
                else if constexpr (std::is_same_v<Model, ArrudaBoyceParams>)
                {
                    return MaterialDefinition::arruda_boyce(to_torchfea(x[0]), to_torchfea(x[1]), to_torchfea(x[2]),
                                                            false);
                }
                else
                {
                    const auto n = static_cast<int64_t>(p.m_mu.size());
                    return MaterialDefinition::ogden(to_torchfea(x.slice(0, 0, n)), to_torchfea(x.slice(0, n, 2 * n)),
                                                     to_torchfea(x[2 * n]));
                }
            },
            p_model);
    }
}
