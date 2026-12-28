#include "document.h"
#include <algorithm>
#include <regex>

namespace morphopt::model
{
    // Missing optional fields are common during editing. Read them without changing the task.
    const Json &field(const Json &value, const std::string &key)
    {
        static const Json absent;
        return value.contains(key) ? value.at(key) : absent;
    }

    std::string text(const Json &value, const std::string &key, const std::string &fallback)
    {
        const auto &v = field(value, key);
        return v.is_string() ? v.get<std::string>() : fallback;
    }

    std::vector<std::string> child_kinds(const std::string &family, const std::string &type)
    {
        if (family == "geometry")
        {
            return {"part"};
        }
        if (family == "materials")
        {
            return {"material"};
        }
        if (family == "loads")
        {
            return {"fea_component"};
        }
        if (family != "part")
        {
            return {};
        }
        if (type == "BoundaryPart" || type == "OffsetBoundaryPart")
        {
            return {"instance", "surface"};
        }
        if (type == "CADPart")
        {
            return {"instance", "cad_operation"};
        }
        return {"instance"};
    }

    Json defaults(const std::string &family, const std::string &type)
    {
        Json params = Json::object();
        if (!catalog().contains(family) || !catalog().at(family).contains(type))
        {
            return params;
        }
        for (const auto &f : catalog().at(family).at(type).at("fields"))
        {
            params[f.at("key").get<std::string>()] = f.at("default");
        }
        return params;
    }
    const Json &children(const Json &doc, const std::string &family)
    {
        return doc.at(module(doc, family)).at("children");
    }

    const Json &catalog()
    {
        static constexpr unsigned char bytes[] = {
#include "resources.inc"
        };
        static const auto data = Json::parse(bytes, bytes + sizeof(bytes));
        return data;
    }

    Path module(const Json &doc, const std::string &kind)
    {
        const auto &nodes = doc.at("root").at("children");
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            if (nodes[i].at("kind") == kind)
            {
                return Path("/root/children") / i;
            }
        }
        throw std::invalid_argument("Missing task section: " + kind);
    }

    Json blank(const std::string &label)
    {
        auto root = make_node("problem", "", label);
        for (const auto &[kind, name] : sections)
        {
            root["children"].push_back(make_node(kind, "", name));
        }
        return {{"label", label}, {"result_folder", "outputs/" + label}, {"root", std::move(root)}};
    }

    Json material(const std::string &type, const std::string &model, bool file)
    {
        Json params = defaults("material", type);
        const auto &models = catalog().at("material_parameters");
        if (!models.contains(model))
        {
            return params;
        }
        const bool simp = type == "SIMP_BSPFieldMaterials";
        const Json selected =
            simp && model.starts_with("NeoHookean") ? Json::array({"mumax", "kappamax"}) : models.at(model);
        auto prune = [&](const Json &keys)
        {
            for (const auto &key : keys)
            {
                if (std::ranges::find(selected, key) == selected.end())
                {
                    params.erase(key.get<std::string>());
                }
            }
        };
        for (const auto &keys : models)
        {
            prune(keys);
        }
        prune({"mumax", "kappamax"});
        if (simp && file)
        {
            for (auto key : {"bounding_box", "simp_field_resolution", "degree", "initial_ratio"})
            {
                params.erase(key);
            }
        }
        else
        {
            params.erase("file");
        }
        if (model == "Ogden")
        {
            params["mu"] = Json::array({params.at("mu")});
        }
        params["material_model"] = model;
        params["type"] = type;
        return params;
    }

    Json change_material(const Json &current, const std::string &law, bool file)
    {
        auto updated = material(current.at("type"), law, file);
        for (auto &[key, value] : updated.items())
        {
            if (key == "material_model" || !current.contains(key))
            {
                continue;
            }
            // Ogden accepts multiple terms. Single-term laws use the first modulus.
            const auto &old = current.at(key);
            if (key == "mu" && law != "Ogden" && old.is_array())
            {
                if (!old.empty())
                {
                    value = old.front();
                }
            }
            else
            {
                value = old;
            }
        }
        return updated;
    }

    /// Set the initial SIMP bounds in part coordinates, before the instance transform.
    void assign_part(const Json &doc, Json &material, const std::string &name, const std::filesystem::path &base)
    {
        const bool changed = text(material, "part_name") != name;
        material["part_name"] = name;
        if (changed)
        {
            material["elementname"] = "";
        }
        if (material.at("type") != "SIMP_BSPFieldMaterials")
        {
            return;
        }
        const bool box = material.contains("bounding_box");
        if (box && changed)
        {
            material["bounding_box"] = defaults("material", "SIMP_BSPFieldMaterials").at("bounding_box");
        }
        for (const auto &part : children(doc, "geometry"))
        {
            if (part.at("name") != name)
            {
                continue;
            }
            const auto &p = part.at("params");
            const auto &type = p.at("type");
            const auto sets = part_sets(part, Json::array(), 0, {}, base);
            if (sets.elements.size() == 1)
            {
                material["elementname"] = sets.elements.front();
            }
            if (!box)
            {
                return;
            }
            if (type == "BoxPart")
            {
                material["bounding_box"] = {0., p.at("length"), 0., p.at("height"), 0., p.at("depth")};
                return;
            }
            for (const auto &node : part.at("children"))
            {
                if (node.at("kind") != "surface")
                {
                    continue;
                }
                const auto &outer = node.at("params");
                if (!field(outer, "r0").is_number() || field(outer, "init_location").size() != 3)
                {
                    return;
                }
                const double r = outer.at("r0");
                const auto &base = outer.at("init_location");
                const double x = base.at(0), y = base.at(1), z = base.at(2);
                const bool sphere = outer.at("type") == "cpgeo_sphere";
                material["bounding_box"] = {x - r,
                                            x + r,
                                            y - r,
                                            y + r,
                                            sphere ? z - r : z,
                                            z + (sphere ? r : outer.at("length").get<double>())};
                return;
            }
        }
    }

    Objectives::Objectives(const Json &settings)
    {
        // Match TaskParser's registration order without rewriting the source document.
        const Path terms("/objective_terms"), fn("/objective_function");
        if (settings.contains(terms))
        {
            for (size_t i = 0; i < settings.at(terms).size(); ++i)
            {
                entries.emplace_back("term_" + std::to_string(i), terms / i);
            }
        }
        const auto variables = fn / "variables";
        if (settings.contains(variables))
        {
            for (const auto &[name, value] : settings.at(variables).items())
            {
                entries.emplace_back(name, variables / name);
            }
        }
        for (const auto &[name, path] : entries)
        {
            sum += (sum.empty() ? "" : " + ") + name;
        }
        expression = settings.contains(fn) ? settings.at(fn).value("expression", sum) : sum;
    }

    // Skip function calls and the exponent in literals such as 1.e-3.
    static const std::regex variable(R"((^|[^\w.])([A-Za-z_]\w*)\b(?!\s*\())");
    std::vector<std::string> expression_variables(const std::string &expression, const std::vector<std::string> &names)
    {
        if (expression.find('?') != std::string::npos ||
            std::ranges::count(expression, '(') != std::ranges::count(expression, ')'))
        {
            return {};
        }
        std::vector<std::string> entries;
        for (std::sregex_iterator it(expression.begin(), expression.end(), variable), end; it != end; ++it)
        {
            entries.push_back((*it)[2]);
        }
        const std::set declared(names.begin(), names.end());
        if (declared.size() != names.size() || std::set(entries.begin(), entries.end()) != declared)
        {
            return {};
        }
        return entries;
    }

    void replace_variable(std::string &expression, const std::string &before, const std::string &after)
    {
        std::string result;
        size_t from = 0;
        for (std::sregex_iterator it(expression.begin(), expression.end(), variable), end; it != end; ++it)
        {
            if ((*it)[2] != before)
            {
                continue;
            }
            result.append(expression, from, it->position(2) - from);
            result += after;
            from = it->position(2) + it->length(2);
        }
        expression = result + expression.substr(from);
    }

    /// Keep expressions attached to their original responses when term indices change.
    static void reorder_terms(Json &settings, int from, int to)
    {
        if (!settings.contains("objective_function") || !settings.at("objective_function").contains("expression"))
        {
            return;
        }
        auto &expression = settings.at("objective_function").at("expression");
        const auto text = expression.get<std::string>();
        if (to >= 0 && text == Objectives(settings).sum)
        {
            return;
        }
        static const std::regex symbol(R"(\bterm_([0-9]+)\b)");
        std::string result;
        std::size_t start = 0;
        for (std::sregex_iterator it(text.begin(), text.end(), symbol), end; it != end; ++it)
        {
            result.append(text, start, it->position() - start);
            int index = std::stoi((*it)[1]);
            if (index == from)
            {
                index = to;
            }
            else if (to < 0 && index > from)
            {
                --index;
            }
            else if (index == to)
            {
                index = from;
            }
            result += index < 0 ? "?" : "term_" + std::to_string(index);
            start = it->position() + it->length();
        }
        expression = result + text.substr(start);
    }

    Json make_node(const std::string &family, const std::string &type, const std::string &name)
    {
        auto p = defaults(family, type.empty() ? family : type);
        auto nodes = Json::array();
        if (family == "part")
        {
            nodes.push_back(make_node("instance", "", name + "-1"));
        }
        if (family == "cad_operation")
        {
            p["operation_id"] = name;
            p["operation_type"] = type;
        }
        else if (family == "material")
        {
            p = material(type, "NeoHookeanLnJ", false);
        }
        else if (!type.empty())
        {
            p["type"] = type;
        }
        else if (family == "steps")
        {
            p["step_values"] = {{"load_case_1", Json::object()}};
        }
        else if (family == "updater")
        {
            p = {{"geometry", Json::array()}, {"materials", Json::array()}};
        }
        else if (family == "objective")
        {
            p = {{"objective_function", {{"expression", ""}, {"variables", Json::object()}}},
                 {"objective_terms", Json::array()},
                 {"metrics_terms", Json::array()}};
        }
        return {{"kind", family}, {"name", name}, {"params", p}, {"children", nodes}};
    }

    Json response(const std::string &kind, const std::string &reference, const std::string &step)
    {
        if (kind == "workspace")
        {
            return {{"type", kind},
                    {"weight", 1.},
                    {"kind", "workspace_plane"},
                    {"reference_point_name", reference},
                    {"gauss_order", 2},
                    {"normalization", 1.},
                    {"inputs", Json::array()},
                    {"case_names", Json::array()}};
        }
        Json result{
            {"type", "displacement"}, {"reference_point_name", reference}, {"step_name", step}, {"component", "ux"}};
        if (kind == "metric")
        {
            result["name"] = "";
        }
        else
        {
            result["direction"] = "target";
            result["target"] = 0.;
            result["weight"] = 1.;
        }
        return result;
    }

    Json load_defaults(const std::string &type, Json values)
    {
        const auto &fields = field(field(catalog().at("fea_component"), type), "values");
        for (auto i = values.size(); i < fields.size(); ++i)
        {
            values.push_back(fields.at(i).at("default"));
        }
        return values;
    }

    Json amplitudes(const Json &doc)
    {
        auto values = Json::object();
        for (const auto &node : children(doc, "loads"))
        {
            auto defaults = load_defaults(text(node.at("params"), "type"));
            if (!defaults.empty())
            {
                values[text(node, "name")] = std::move(defaults);
            }
        }
        return values;
    }

    std::vector<std::string> names(const Json &doc, const std::string &family)
    {
        std::vector<std::string> result;
        if (family == "step" || family == "variable")
        {
            const auto path = family == "step"
                                  ? module(doc, "steps") / "params" / "step_values"
                                  : module(doc, "objective") / "params" / "objective_function" / "variables";
            if (doc.contains(path))
            {
                for (const auto &[name, _] : doc.at(path).items())
                {
                    result.push_back(name);
                }
            }
        }
        else
        {
            const auto kind = family == "rp" ? "ReferencePoint" : family;
            auto collect = [&](auto &self, const Json &node) -> void
            {
                const auto &params = field(node, "params");
                if (field(node, "kind") == kind || text(params, "type", text(params, "operation_type")) == kind)
                {
                    const auto id = text(params, "operation_id", text(node, "name"));
                    if (!id.empty())
                    {
                        result.push_back(id);
                    }
                }
                for (const auto &child : field(node, "children"))
                {
                    self(self, child);
                }
            };
            collect(collect, field(doc, "root"));
        }
        return result;
    }

    std::vector<Path> cad_parts(const Json &doc)
    {
        std::vector<Path> parts;
        const Path modules("/root/children");
        for (const auto &[i, node] : doc.at(modules).items())
        {
            if (node.at("kind") == "geometry")
            {
                for (const auto &[j, part] : node.at("children").items())
                {
                    if (part.at("params").value("type", "") == "CADPart")
                    {
                        parts.push_back(modules / i / "children" / j);
                    }
                }
            }
        }
        return parts;
    }

    int surface_count(const Json &part)
    {
        return part.contains("children") ? std::ranges::count_if(part.at("children"), [](const Json &node)
                                                                 { return node.at("kind") == "surface"; })
                                         : 0;
    }

    std::string unique_name(const std::vector<std::string> &names, const std::string &prefix)
    {
        for (int i = 1;; ++i)
        {
            auto value = prefix + std::to_string(i);
            if (std::ranges::find(names, value) == names.end())
            {
                return value;
            }
        }
    }

    Json new_child(const Json &doc, const Path &parent, const std::string &family, const std::string &type,
                   const std::filesystem::path &base)
    {
        auto prefix = catalog()
                          .at(family)
                          .at(type.empty() ? family : type)
                          .value("prefix", family == "part" ? "part" : family + "_");
        if (family == "instance")
        {
            prefix = doc.at(parent / "name").get<std::string>() + "-";
        }
        if (family == "cad_operation")
        {
            prefix = type + "-";
        }
        const auto name = family == "surface" ? "" : unique_name(names(doc, family), prefix);
        auto node = make_node(family, family == "instance" ? "" : type, name);
        auto &params = node.at("params");
        if (type == "cpgeo_cylinder")
        {
            params["fix_end_caps"] = surface_count(doc, doc.at(parent / "name")) == 0;
        }
        if (family == "material")
        {
            auto parts = names(doc, "part");
            if (parts.size() == 1)
            {
                assign_part(doc, params, parts.front(), base);
            }
        }
        if (family == "fea_component")
        {
            for (auto &[key, v] : params.items())
            {
                if (key.starts_with("instance_name") || key.starts_with("rp_name"))
                {
                    const auto options = names(doc, key.starts_with("rp_name") ? "ReferencePoint" : "instance");
                    if (options.size() == 1)
                    {
                        v = options.front();
                    }
                }
            }
        }
        return node;
    }

    Path insert(Json &doc, const Path &parent, Json node, const std::string &copy_from)
    {
        const auto list = parent / "children";
        auto &nodes = doc.at(list);
        auto pos = nodes.end();
        if (node.at("kind") == "instance")
        {
            pos = std::ranges::find_if(nodes, [](const Json &n) { return n.at("kind") != "instance"; });
        }
        const auto index = pos - nodes.begin();
        const auto &item = *nodes.insert(pos, node);
        if (item.at("kind") == "surface")
        {
            remap_surfaces(doc, doc.at(parent), -1, -1);
        }
        if (item.at("kind") == "fea_component")
        {
            const auto name = item.at("name").get<std::string>();
            auto initial = amplitudes(doc);
            for (auto &row : doc.at(module(doc, "steps") / "params" / "step_values"))
            {
                if (!copy_from.empty() && row.contains(copy_from))
                {
                    auto values = row.at(copy_from);
                    row[name] = std::move(values);
                }
                else if (initial.contains(name))
                {
                    row[name] = initial.at(name);
                }
            }
        }
        return list / index;
    }

    void erase_response(Json &doc, const Path &path)
    {
        const auto list = path.parent_pointer();
        auto &items = doc.at(list);
        const bool native = list.back() == "objective_terms";
        auto &settings = doc.at(module(doc, "objective") / "params");
        const Path expression("/objective_function/expression");
        if ((native || list.back() == "variables") && settings.contains(expression))
        {
            auto &formula = settings.at(expression).get_ref<std::string &>();
            const Objectives responses(settings);
            const auto id = native ? "term_" + path.back() : path.back();
            std::vector<std::string> keys;
            for (const auto &[key, _] : responses.entries)
            {
                keys.push_back(key);
            }
            const auto operands = expression_variables(formula, keys);
            const auto sum = [&](const std::string &skip)
            {
                std::string result;
                for (const auto &key : operands)
                {
                    if (key != skip)
                    {
                        result += (result.empty() ? "" : " + ") + key;
                    }
                }
                return result;
            };
            // Preserve the user's operand order in a plain sum. Mark gaps in custom expressions.
            if (keys.size() == 1 || formula == sum({}))
            {
                formula = keys.size() == 1 ? "" : sum(id);
            }
            else if (!native)
            {
                replace_variable(formula, id, "?");
            }
            if (native)
            {
                reorder_terms(settings, std::stoi(path.back()), -1);
            }
        }
        if (items.is_object())
        {
            items.erase(path.back());
        }
        else
        {
            items.erase(std::stoul(path.back()));
        }
    }

    void rearrange(Json &doc, const Path &list, int from, int to)
    {
        if (to < 0 && (list.back() == "objective_terms" || list.back() == "metrics_terms"))
        {
            case_references(doc, list / from).apply(doc, true);
            return;
        }
        auto &items = doc.at(list);
        const auto item = items.at(from);
        const bool child = list.back() == "children";
        const bool surface = child && item.at("kind") == "surface";
        const auto ordinal = [&](int end)
        {
            return int(std::count_if(items.begin(), items.begin() + end,
                                     [](const Json &node) { return node.at("kind") == "surface"; }));
        };
        const int before = surface ? ordinal(from) : -1;
        if (to < 0 && child && !surface)
        {
            remove_references(doc, item);
        }
        items.erase(items.begin() + from);
        if (to >= 0)
        {
            items.insert(items.begin() + to, item);
        }
        if (surface)
        {
            remap_surfaces(doc, doc.at(list.parent_pointer()), before, to < 0 ? -1 : ordinal(to));
        }
        if (list.back() == "objective_terms")
        {
            reorder_terms(doc.at(list.parent_pointer()), from, to);
        }
    }
}
