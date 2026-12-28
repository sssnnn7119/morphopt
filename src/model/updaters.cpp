#include "document.h"
#include <algorithm>

namespace morphopt::model
{
    void sync_volume_blocks(Json &doc)
    {
        const auto path = module(doc, "updater") / "params" / "materials";
        if (!doc.contains(path) || doc.at(path).empty())
        {
            return;
        }
        std::map<std::string, std::string> blocks;
        for (const auto &node : children(doc, "materials"))
        {
            blocks[text(node, "name")] = text(node.at("params"), "elementname");
        }
        for (auto &config : doc.at(path))
        {
            if (config.contains("constraints"))
            {
                for (auto &term : config.at("constraints"))
                {
                    if (field(term, "type") == "VolFrac")
                    {
                        term["params"]["elementname"] = blocks[text(config, "material_name")];
                    }
                }
            }
        }
    }

    bool is_updatable(const std::string &type)
    {
        return type.ends_with("BoundaryPart") || type == "SIMP_BSPFieldMaterials";
    }

    std::vector<Path> updater_targets(const Json &doc, bool material, const std::string &current)
    {
        const auto group = material ? "materials" : "geometry";
        const auto key = material ? "material_name" : "part_name";
        const auto root = module(doc, group) / "children";
        const auto &configs = doc.at(module(doc, "updater") / "params" / group);
        std::vector<Path> paths;
        for (const auto &[index, node] : doc.at(root).items())
        {
            const auto &name = node.at("name");
            if (is_updatable(text(node.at("params"), "type")) &&
                (name == current ||
                 std::ranges::none_of(configs, [&](const Json &u) { return field(u, key) == name; })))
            {
                paths.push_back(root / index);
            }
        }
        return paths;
    }

    static const Json &part(const Json &doc, const std::string &name)
    {
        for (const auto &node : children(doc, "geometry"))
        {
            if (node.at("name") == name)
            {
                return node;
            }
        }
        static const Json missing;
        return missing;
    }

    int surface_count(const Json &doc, const std::string &name)
    {
        return surface_count(part(doc, name));
    }

    static bool has_penalty(const Json &config, const std::string &type)
    {
        return std::ranges::any_of(field(config, "constraints"),
                                   [&](const Json &item) { return field(item, "type") == type; });
    }

    std::vector<std::string> term_options(const Json &doc, const Json &config, const std::string &family)
    {
        const bool material = config.contains("material_name");
        const auto &target = part(doc, text(config, "part_name"));
        const bool offset = field(field(target, "params"), "type") == "OffsetBoundaryPart";
        static const std::set<std::string> density{
            "Sensitivity", "QuadraticSensitivity", "DensityFieldMinimize", "MinValue", "MaxValue", "VolFrac"};
        std::vector<std::string> options;
        for (const auto &item : catalog().at("ordered").at(family).at("keys"))
        {
            const auto &type = item.get_ref<const std::string &>();
            if (family == "strategy" ? material && type != "FixedUpdate" : material != density.contains(type))
            {
                continue;
            }
            if (std::ranges::find(offset_penalties, type) != offset_penalties.end() &&
                (!offset || has_penalty(config, type)))
            {
                continue;
            }
            options.push_back(type);
        }
        return options;
    }

    void retarget(const Json &doc, Json &config, const std::string &name)
    {
        const auto &from = part(doc, text(config, "part_name"));
        const auto &to = part(doc, name);
        const bool offset = field(field(to, "params"), "type") == "OffsetBoundaryPart";
        auto &terms = config.at("constraints");
        for (auto it = terms.begin(); it != terms.end();)
        {
            const auto type = text(*it, "type");
            if (!offset && std::ranges::find(offset_penalties, type) != offset_penalties.end())
            {
                it = terms.erase(it);
                continue;
            }
            if (type == "Distance")
            {
                auto &matrix = it->at("params").at("min_distance");
                matrix = distance_matrix(matrix, surface_count(to));
            }
            ++it;
        }
        if (offset && field(field(from, "params"), "type") != "OffsetBoundaryPart")
        {
            for (const auto &type : offset_penalties)
            {
                if (!has_penalty(config, type))
                {
                    terms.push_back(term(type));
                }
            }
        }
        config["part_name"] = name;
    }

    Json distance_matrix(const Json &values, int count, const std::vector<int> &order)
    {
        if (!values.is_array())
        {
            return values;
        }
        Json result(count, Json(count, 2.5));
        for (int i = 0; i < count; ++i)
        {
            const int row = order.empty() ? i : order[i];
            if (row < 0 || row >= int(values.size()))
            {
                continue;
            }
            const auto &source = values[row];
            for (int j = 0; j < count; ++j)
            {
                const int column = order.empty() ? j : order[j];
                if (source.is_array() && column >= 0 && column < int(source.size()))
                {
                    result[i][j] = source[column];
                }
                else if (source.is_number() && column == 0)
                {
                    result[i][j] = source;
                }
            }
        }
        return result;
    }

    Json term(const std::string &type, int surfaces)
    {
        for (auto family : {"strategy", "surface_constraint", "objective_term", "penalty_term"})
        {
            if (!catalog().at(family).contains(type))
            {
                continue;
            }
            Json result = {{"type", type}, {"params", defaults(family, type)}};
            if (type == "Distance")
            {
                result["params"]["min_distance"] = distance_matrix(Json::array(), surfaces);
            }
            if (catalog().at("surface_constraint").contains(type))
            {
                result["surface_index"] = nullptr;
            }
            if (type.ends_with("Relation"))
            {
                result["related_surface_index"] = nullptr;
            }
            return result;
        }
        throw std::invalid_argument("Unknown update term: " + type);
    }
    Json updater(const Json &target)
    {
        const bool mat = target.value("kind", "") == "material";
        const int count = surface_count(target);
        Json penalties = Json::array();
        for (auto t :
             mat ? std::vector{"MinValue", "MaxValue", "VolFrac"} : std::vector{"Fairness", "Distance", "Cylinder"})
        {
            penalties.push_back(term(t, count));
        }
        if (target.contains("params") && target.at("params").value("type", "") == "OffsetBoundaryPart")
        {
            for (const auto &t : offset_penalties)
            {
                penalties.push_back(term(t));
            }
        }
        return {{mat ? "material_name" : "part_name", target.value("name", "")},
                {"max_step_iter", 50},
                {"max_step_length", mat ? 1. : .5},
                {"update_strategy", term(mat ? "FixedUpdate" : "AdaptiveShapeUpdate")},
                {"objective_functions", Json::array({term(mat ? "Sensitivity" : "ShapeDerivative")})},
                {"constraints", penalties},
                {mat ? "if_update" : "symmetry_constraints", mat ? Json(true) : Json::array()}};
    }
}
