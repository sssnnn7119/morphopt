#include "optcore/modelparams/materials/models.h"

#include "optcore/validation.h"

#include <part/elements/materials/arruda_boyce.h>
#include <part/elements/materials/gent.h>
#include <part/elements/materials/linear_elastic.h>
#include <part/elements/materials/mooney_rivlin.h>
#include <part/elements/materials/neo_hookean.h>
#include <part/elements/materials/neo_hookean_lnj.h>
#include <part/elements/materials/ogden.h>
#include <part/elements/materials/yeoh.h>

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

    std::shared_ptr<torchfea::MaterialDefinition> MaterialModels::create_material(const MaterialParameters &p_model,
                                                                                  const at::Tensor &p_design)
    {
        const auto x = p_design.defined() ? p_design : parameters(p_model);
        return std::visit(
            [&]<typename Model>(const Model &p) -> std::shared_ptr<torchfea::MaterialDefinition>
            {
                using namespace torchfea;
                if constexpr (std::is_same_v<Model, LinearElasticParams>)
                {
                    return std::make_shared<LinearElasticDefinition>(LinearElasticParameters(x[0], x[1]));
                }
                else if constexpr (std::is_same_v<Model, NeoHookeanParams>)
                {
                    return std::make_shared<NeoHookeanDefinition>(NeoHookeanParameters(x[0], x[1]));
                }
                else if constexpr (std::is_same_v<Model, NeoHookeanLnJParams>)
                {
                    return std::make_shared<NeoHookeanLnJDefinition>(NeoHookeanLnJParameters(x[0], x[1]));
                }
                else if constexpr (std::is_same_v<Model, MooneyRivlinParams>)
                {
                    return std::make_shared<MooneyRivlinDefinition>(MooneyRivlinParameters(x[0], x[1], x[2]));
                }
                else if constexpr (std::is_same_v<Model, YeohParams>)
                {
                    return std::make_shared<YeohDefinition>(YeohParameters(x[0], x[1], x[2], x[3]));
                }
                else if constexpr (std::is_same_v<Model, GentParams>)
                {
                    return std::make_shared<GentDefinition>(GentParameters(x[0], x[1], x[2]));
                }
                else if constexpr (std::is_same_v<Model, ArrudaBoyceParams>)
                {
                    return std::make_shared<ArrudaBoyceDefinition>(ArrudaBoyceParameters(x[0], x[1], x[2]));
                }
                else
                {
                    const auto n = static_cast<int64_t>(p.m_mu.size());
                    return std::make_shared<OgdenDefinition>(
                        OgdenParameters(x.slice(0, 0, n), x.slice(0, n, 2 * n), x[2 * n]));
                }
            },
            p_model);
    }
}
