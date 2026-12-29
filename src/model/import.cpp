#include "document.h"

#include <algorithm>

namespace morphopt::model
{
    namespace
    {
        /// Rebuild only known fields. Preserve the declaration order of named cases and variables.
        struct Reader
        {
            bool zh;
            std::vector<std::string> notices;
            std::map<std::string, Json> parts;
            int total = 0;

            void missing(const std::string &path, const std::string &keys)
            {
                notices.push_back(path + (zh ? "：缺失内容已采用默认值：" : ": used defaults for missing entries: ") +
                                  keys);
            }

            void skip(const std::string &path, const std::string &reason = {})
            {
                notices.push_back(
                    path +
                    (zh ? "：已跳过无法读取或不支持的内容 · " : ": skipped unsupported or unreadable content · ") +
                    (reason.empty() ? (zh ? "应为对象" : "expected an object") : reason));
            }

            Json mapping(const Json &source, Json base, const std::string &path,
                         const std::set<std::string> &optional = {})
            {
                if (!source.is_object())
                {
                    skip(path);
                    return base;
                }
                Json result = Json::object();
                for (const auto &[key, value] : source.items())
                {
                    if (base.contains(key) || optional.contains(key))
                    {
                        result[key] = value;
                    }
                    else
                    {
                        notices.push_back(path + (zh ? "：已忽略不支持的字段：" : ": ignored unsupported field: ") +
                                          key);
                    }
                }
                for (const auto &[key, value] : base.items())
                {
                    if (!source.contains(key))
                    {
                        result[key] = value;
                        if (!path.ends_with(".params"))
                        {
                            missing(path, key);
                        }
                    }
                }
                return result;
            }

            Json sequence(const Json &source, const std::string &path, const auto &project)
            {
                Json result = Json::array();
                if (!source.is_array())
                {
                    skip(path, zh ? "应为列表" : "expected a list");
                    return result;
                }
                for (const auto &[i, item] : source.items())
                {
                    const auto where = path + "[" + i + "]";
                    if (!item.is_object())
                    {
                        skip(where);
                        continue;
                    }
                    auto restored = project(item, where);
                    if (!restored.empty())
                    {
                        result.push_back(std::move(restored));
                    }
                }
                return result;
            }

            Json objective(const Json &entry, const std::string &path, bool metric)
            {
                const auto type = text(entry, "type", "displacement");
                Json base;
                if (type == "displacement" || (!metric && type == "workspace"))
                {
                    base = response(metric ? "metric" : type);
                    base.erase("name");
                }
                else if (type == (metric ? "custom" : "custom_loss"))
                {
                    base = {{"type", type}, {"body", ""}};
                    if (!metric)
                    {
                        base["weight"] = 1.;
                    }
                }
                else
                {
                    skip(path, type);
                    return {};
                }
                auto result = mapping(entry, base, path, {"id", "name", "case_signature"});
                if (type == "workspace")
                {
                    result["inputs"] =
                        sequence(result.at("inputs"), path + ".inputs", [&](const Json &input, const std::string &where)
                                 { return mapping(input, {{"parameters", Json::array()}, {"upper", 0.}}, where); });
                }
                return result;
            }

            Json update(const Json &entry, const std::string &path, bool material)
            {
                const auto it = parts.find(text(entry, "part_name"));
                const auto target = material            ? Json{{"kind", "material"}}
                                    : it == parts.end() ? Json::object()
                                                        : it->second;
                const auto count = it == parts.end() ? total : surface_count(target);
                auto base = updater(target);
                base[material ? "material_name" : "part_name"] = "";
                auto config = mapping(entry, base, path);
                const auto project = [&](const Json &source, const std::string &where, const std::string &family,
                                         const std::string &fallback) -> Json
                {
                    const auto type = text(source, "type", fallback);
                    if (!catalog().at(family).contains(type) ||
                        (family == "strategy" && material && type != "FixedUpdate"))
                    {
                        skip(where, type);
                        return {};
                    }
                    const auto schema = term(type, count);
                    auto result = mapping(source, schema, where);
                    auto params = mapping(result.at("params"), schema.at("params"), where + ".params");
                    if (type == "Distance" && !material)
                    {
                        params["min_distance"] = distance_matrix(params.at("min_distance"), count);
                    }
                    result["params"] = std::move(params);
                    return result;
                };
                auto policy = project(config.at("update_strategy"), path + ".update_strategy", "strategy", "");
                config["update_strategy"] = policy.empty() ? base.at("update_strategy") : std::move(policy);
                const auto group = [&](const std::string &key, const std::string &family)
                {
                    const auto &items = base.at(key);
                    const std::string fallback =
                        items.empty() ? catalog().at("ordered").at(family).at("keys").at(0) : items[0].at("type");
                    config[key] =
                        sequence(config.at(key), path + "." + key, [&](const Json &source, const std::string &where)
                                 { return project(source, where, family, fallback); });
                };
                group("objective_functions", "objective_term");
                group("constraints", "penalty_term");
                if (!material)
                {
                    group("symmetry_constraints", "surface_constraint");
                }
                return config;
            }

            Json node(const Json &source, const std::string &path)
            {
                const auto kind = text(source, "kind");
                auto result = mapping(
                    source, {{"kind", kind}, {"name", ""}, {"params", Json::object()}, {"children", Json::array()}},
                    path);
                const auto &raw = result.at("params");
                const auto &types = field(field(catalog().at("ordered"), kind), "keys");
                std::string type;
                if (!types.empty())
                {
                    const std::string key = kind == "cad_operation" ? "operation_type" : "type";
                    type = text(raw, key, types.front());
                    if (std::find(types.begin(), types.end(), type) == types.end())
                    {
                        skip(path, key + "=" + type);
                        return {};
                    }
                    if (!raw.contains(key))
                    {
                        missing(path, key + "=" + type);
                    }
                }
                auto schema = make_node(kind, type, text(result, "name")).at("params");
                std::set<std::string> optional;
                if (kind == "material")
                {
                    schema = material(type, text(raw, "material_model", "NeoHookeanLnJ"), raw.contains("file"));
                    schema["type"] = type;
                    for (const auto &field : catalog().at(kind).at(type).at("fields"))
                    {
                        optional.insert(field.at("key").get<std::string>());
                    }
                }
                if (kind == "steps")
                {
                    optional.insert("generated_by");
                }
                if (kind == "objective")
                {
                    schema = Json::object();
                    optional = {"objective_function", "objective_terms", "metrics_terms"};
                }
                if (type == "StepImport")
                {
                    schema.erase("file");
                    optional = {"file", "data", "filename"};
                }
                if (!raw.contains("sensitivity"))
                {
                    schema.erase("sensitivity");
                }
                if (type == "ContactSelf" && !raw.contains("penalty_threshold_h"))
                {
                    schema.erase("penalty_threshold_h");
                }
                auto params = mapping(raw, std::move(schema), path + ".params", optional);
                if (kind == "updater")
                {
                    for (const std::string group : {"geometry", "materials"})
                    {
                        params[group] =
                            sequence(params.at(group), path + "." + group, [&](const auto &item, const auto &where)
                                     { return update(item, where, group == "materials"); });
                    }
                }
                if (kind == "objective")
                {
                    for (const std::string key : {"objective_terms", "metrics_terms"})
                    {
                        if (params.contains(key))
                        {
                            params[key] =
                                sequence(params.at(key), path + "." + key, [&](const auto &item, const auto &where)
                                         { return objective(item, where, key == "metrics_terms"); });
                        }
                    }
                }
                result["params"] = std::move(params);
                if (kind == "problem")
                {
                    return result;
                }
                const auto allowed = child_kinds(kind, type);
                result["children"] = sequence(result.at("children"), path + ".children",
                                              [&](const auto &child, const auto &where) -> Json
                                              {
                                                  const auto category = text(child, "kind");
                                                  if (std::ranges::find(allowed, category) == allowed.end())
                                                  {
                                                      skip(where, category);
                                                      return {};
                                                  }
                                                  return node(child, where);
                                              });
                if (kind == "part")
                {
                    parts[text(result, "name")] = result;
                    total += surface_count(result);
                }
                return result;
            }
        };
    }

    std::pair<Json, std::vector<std::string>> import_document(const Json &source, bool chinese)
    {
        Reader reader{chinese};
        auto result = reader.mapping(
            source,
            {{"label", "Untitled"}, {"result_folder", ".results/"}, {"root", make_node("problem", "", "Untitled")}},
            "document", {"quickstart"});
        auto &root = result.at("root");
        if (text(root, "kind") != "problem")
        {
            reader.missing("root", "kind=problem");
            if (!root.is_object())
            {
                root = Json::object();
            }
            root["kind"] = "problem";
        }
        root = reader.node(root, "root");
        const auto &present = root.at("children");
        if (!present.is_array())
        {
            reader.skip("root.children", chinese ? "应为列表" : "expected a list");
        }
        std::map<std::string, size_t> indices;
        for (size_t i = 0; present.is_array() && i < present.size(); ++i)
        {
            const auto kind = text(present[i], "kind");
            if (std::ranges::find(sections, kind, &Section::kind) == std::end(sections) ||
                !indices.emplace(kind, i).second)
            {
                reader.skip("root.children[" + std::to_string(i) + "]", kind);
            }
        }
        // Geometry precedes updater matrices even when the source file lists its sections out of order.
        Json nodes = Json::array();
        for (const auto &[kind, name] : sections)
        {
            if (const auto it = indices.find(kind); it != indices.end())
            {
                nodes.push_back(reader.node(present[it->second], "root.children[" + std::to_string(it->second) + "]"));
            }
            else
            {
                reader.missing("root", kind);
                nodes.push_back(make_node(kind, "", name));
            }
        }
        root["children"] = std::move(nodes);
        sync_volume_blocks(result);
        return {std::move(result), std::move(reader.notices)};
    }
}
