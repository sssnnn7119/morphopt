#include "optcore/task_parser.h"

namespace morphopt
{
    MaterialModels::MaterialParameters TaskParser::parse_material(const Json &p_settings)
    {
        const auto model = text(p_settings, "material_model");
        if (model == "LinearElastic")
        {
            return MaterialModels::LinearElasticParams{positive(p_settings, "E"), p_settings.at("nu").get<double>()};
        }

        if (model == "NeoHookean" || model == "NeoHookeanLnJ")
        {
            const bool simp = p_settings.value("type", "") == "SIMP_BSPFieldMaterials";
            const auto mu = positive(p_settings, simp ? "mumax" : "mu");
            const auto kappa = positive(p_settings, simp ? "kappamax" : "kappa");
            if (model == "NeoHookean")
            {
                return MaterialModels::NeoHookeanParams{mu, kappa};
            }
            return MaterialModels::NeoHookeanLnJParams{mu, kappa};
        }

        const auto kappa = positive(p_settings, "kappa");
        if (model == "MooneyRivlin")
        {
            return MaterialModels::MooneyRivlinParams{p_settings.at("c10").get<double>(),
                                                      p_settings.at("c01").get<double>(), kappa};
        }
        if (model == "Yeoh")
        {
            return MaterialModels::YeohParams{p_settings.at("c1").get<double>(), p_settings.at("c2").get<double>(),
                                              p_settings.at("c3").get<double>(), kappa};
        }
        if (model == "Gent")
        {
            return MaterialModels::GentParams{positive(p_settings, "mu"), positive(p_settings, "Jm"), kappa};
        }
        if (model == "ArrudaBoyce")
        {
            return MaterialModels::ArrudaBoyceParams{positive(p_settings, "mu"), positive(p_settings, "N"), kappa};
        }
        if (model == "Ogden")
        {
            const auto terms = [&](const char *p_name)
            {
                const auto &value = p_settings.at(p_name);
                return value.is_array() ? value.get<std::vector<double>>() : std::vector<double>{value.get<double>()};
            };
            return MaterialModels::OgdenParams{terms("mu"), terms("alpha"), kappa};
        }
        throw std::invalid_argument("Unsupported material model: " + model);
    }
}
