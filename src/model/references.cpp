#include "document.h"
#include "python.h"
#include <algorithm>
#include <map>
#include <regex>
#include <set>

namespace morphopt::model
{
    void assign_reference(const Json &doc, Json &params, const std::string &key, const std::string &value,
                          const std::filesystem::path &base)
    {
        if (field(params, key) == value)
        {
            return;
        }
        const auto previous = text(params, "obj_name");
        params[key] = value;
        if (key == "mesh_file" || key == "inp_part_name")
        {
            if (key == "mesh_file")
            {
                const auto parts = inp_parts(base / std::filesystem::path(std::u8string(value.begin(), value.end())));
                params["inp_part_name"] = parts.size() == 1 ? parts.front().name : "";
            }
            params["exterior_surface"] = "";
        }
        else if (key == "obj_type" || key == "obj_name")
        {
            const auto filter = text(params, "obj_type", "auto");
            const auto id = text(params, "obj_name");
            const auto matches = [&](const std::string &kind)
            {
                const auto ids = names(doc, kind);
                return std::ranges::find(ids, id) != ids.end();
            };
            if ((filter == "rp" || !matches("instance")) && (filter == "instance" || !matches("ReferencePoint")))
            {
                params["obj_name"] = "";
            }
            if (previous != text(params, "obj_name"))
            {
                params["s"] = 0;
            }
        }
        else if (key.starts_with("instance_name"))
        {
            for (auto &[dependent, target] : params.items())
            {
                if (instance_field(dependent) == key)
                {
                    target = "";
                }
            }
        }
    }

    static void update_sets(Json &doc, Json &part, const CapReader &read_caps, const std::vector<int> &order)
    {
        const auto sets = part_sets(part, doc.at(module(doc, "updater") / "params" / "geometry"), 0, read_caps);
        std::set<std::string> instances;
        for (const auto &node : part.at("children"))
        {
            if (node.at("kind") == "instance")
            {
                instances.insert(node.at("name"));
            }
        }
        auto resolve = [&](const std::string &key, std::string name)
        {
            static const std::regex pattern("surface_([0-9]+)(_.*)");
            std::smatch match;
            if (!order.empty() && std::regex_match(name, match, pattern))
            {
                const auto pos = std::ranges::find(order, std::stoi(match[1]));
                if (pos == order.end())
                {
                    return std::string();
                }
                name = "surface_" + std::to_string(pos - order.begin()) + match[2].str();
            }
            const auto &valid = sets.for_field(key);
            return std::ranges::find(valid, name) != valid.end() ? name : std::string();
        };
        auto &params = part.at("params");
        const auto exterior = params.value("exterior_surface", "");
        if (exterior != "surface_0_All")
        {
            auto mapped = resolve("exterior_surface", exterior);
            params["exterior_surface"] = mapped.empty() ? "surface_0_All" : mapped;
        }
        for (auto &load : doc.at(module(doc, "loads") / "children"))
        {
            auto &p = load.at("params");
            for (auto &[key, value] : p.items())
            {
                const auto instance = instance_field(key);
                if (!instance.empty() && instances.contains(p.value(instance, "")) && value.is_string())
                {
                    value = resolve(key, value.get<std::string>());
                }
            }
        }
    }

    void sync_sets(Json &doc, Json &part, const CapReader &read_caps)
    {
        update_sets(doc, part, read_caps, {});
    }

    /// Map both axes of the distance matrix and all references in the same permutation.
    void remap_surfaces(Json &doc, Json &part, int from, int to)
    {
        const int n = surface_count(doc, part.at("name"));
        std::vector<int> order;
        for (int i = 0; i < n + (from >= 0 && to < 0); ++i)
        {
            order.push_back(i);
        }
        if (from >= 0)
        {
            order.erase(order.begin() + from);
            if (to >= 0)
            {
                order.insert(order.begin() + to, from);
            }
        }
        else
        {
            // The appended surface has no predecessor, even if its index once existed.
            order.back() = -1;
        }
        auto index = [&](int old) { return int(std::ranges::find(order, old) - order.begin()); };
        for (auto &u : doc.at(module(doc, "updater") / "params" / "geometry"))
        {
            if (u.at("part_name") == part.at("name"))
            {
                for (auto &entry : u.at("constraints"))
                {
                    if (entry.at("type") == "Distance")
                    {
                        auto &d = entry.at("params").at("min_distance");
                        d = distance_matrix(d, n, order);
                    }
                }
                if (!u.contains("symmetry_constraints"))
                {
                    continue;
                }
                auto &sym = u.at("symmetry_constraints");
                for (auto it = sym.begin(); it != sym.end();)
                {
                    bool drop = false;
                    for (auto key : {"surface_index", "related_surface_index"})
                    {
                        if (it->contains(key) && it->at(key).is_number_integer())
                        {
                            int i = index(it->at(key));
                            drop |= i == n;
                            (*it)[key] = i;
                        }
                    }
                    if (drop)
                    {
                        it = sym.erase(it);
                    }
                    else
                    {
                        ++it;
                    }
                }
            }
        }
        update_sets(doc, part, {}, order);
    }

    CaseReferences case_references(const Json &doc, const Path &term, const std::string &name)
    {
        const auto params = module(doc, "objective") / "params";
        CaseReferences result;
        result.name = name;
        std::set<std::string> candidates;
        auto inspect = [&](const Path &path)
        {
            const auto &value = doc.at(path);
            std::set<std::string> ids;
            for (auto key : {"step", "step_name"})
            {
                if (value.contains(key) && value.at(key).is_string())
                {
                    ids.insert(value.at(key));
                }
            }
            for (auto key : {"steps", "case_names"})
            {
                if (value.contains(key))
                {
                    for (const auto &entry : value.at(key))
                    {
                        if (entry.is_string())
                        {
                            ids.insert(entry);
                        }
                    }
                }
            }
            if (path == term || (!name.empty() && ids.contains(name)))
            {
                result.affected.push_back(path);
                candidates.merge(ids);
                if (value.contains("id"))
                {
                    result.owners.insert(value.at("id"));
                }
            }
            else
            {
                result.retained.merge(ids);
                if (text(value, "type") == "python" && field(value, "source").is_string())
                {
                    for (const auto &literal : python_literals(value.at("source").get_ref<const std::string &>()))
                    {
                        result.retained.insert(literal.value);
                    }
                }
            }
        };
        const auto variables = params / "objective_function" / "variables";
        if (doc.contains(variables))
        {
            for (const auto &[key, value] : doc.at(variables).items())
            {
                inspect(variables / key);
            }
        }
        // Collect array paths in deletion order so earlier indices remain stable.
        for (auto group : {"objective_terms", "metrics_terms"})
        {
            if (doc.contains(params / group))
            {
                for (size_t i = doc.at(params / group).size(); i > 0; --i)
                {
                    inspect(params / group / (i - 1));
                }
            }
        }
        const auto groups = module(doc, "solver") / "params" / "task_step_list";
        if (doc.contains(groups))
        {
            for (const auto &group : doc.at(groups))
            {
                for (const auto &id : group)
                {
                    if (id.is_string())
                    {
                        result.retained.insert(id);
                    }
                }
            }
        }
        if (!result.affected.empty())
        {
            const auto &owners = field(doc.at(module(doc, "steps") / "params"), "generated_by");
            for (const auto &id : names(doc, "step"))
            {
                if (id != name && !result.retained.contains(id) &&
                    (candidates.contains(id) || result.owners.contains(text(owners, id))))
                {
                    result.unused.push_back(id);
                }
            }
        }
        return result;
    }

    void CaseReferences::apply(Json &doc, bool remove_terms, bool remove_unused) const
    {
        for (const auto &path : affected)
        {
            if (remove_terms)
            {
                erase_response(doc, path);
                continue;
            }
            auto &term = doc.at(path);
            for (const auto *key : {"step_name", "step"})
            {
                if (term.contains(key))
                {
                    term[key] = "";
                }
            }
            // A workspace requires a complete quadrature rule. Python may select any subset.
            if (term.contains("case_names"))
            {
                term["case_names"] = Json::array();
            }
            if (term.contains("steps"))
            {
                auto &steps = term.at("steps");
                steps.erase(std::remove(steps.begin(), steps.end(), name), steps.end());
            }
        }
        std::set<std::string> discarded;
        if (!name.empty())
        {
            discarded.insert(name);
        }
        if (remove_terms && remove_unused)
        {
            discarded.insert(unused.begin(), unused.end());
        }
        auto &params = doc.at(module(doc, "steps") / "params");
        for (const auto &id : discarded)
        {
            params.at("step_values").erase(id);
        }
        if (params.contains("generated_by"))
        {
            auto &generated = params.at("generated_by");
            for (auto it = generated.begin(); it != generated.end();)
            {
                const bool detach = remove_terms && owners.contains(it.value().get<std::string>());
                it = detach || discarded.contains(it.key()) ? generated.erase(it) : std::next(it);
            }
        }
        const auto path = module(doc, "solver") / "params" / "task_step_list";
        if (!discarded.empty() && doc.contains(path))
        {
            auto &groups = doc.at(path);
            for (auto &group : groups)
            {
                group.erase(std::remove_if(group.begin(), group.end(),
                                           [&](const Json &id) { return discarded.contains(id.get<std::string>()); }),
                            group.end());
            }
            groups.erase(std::remove_if(groups.begin(), groups.end(), [](const Json &g) { return g.empty(); }),
                         groups.end());
        }
    }

    /// Rename declared references only. Preserve load-case registration order.
    void rename(Json &doc, const std::string &kind, const std::string &before, const std::string &after)
    {
        if (before.empty() || before == after)
        {
            return;
        }
        if (after.empty() && kind == "step")
        {
            case_references(doc, Path{}, before).apply(doc, false);
            return;
        }
        if (after.empty() && kind == "variable")
        {
            const auto path = module(doc, "objective") / "params" / "objective_function" / "variables" / before;
            case_references(doc, path).apply(doc, true);
            return;
        }
        static const std::map<std::string, std::set<std::string>> refs{
            {"part", {"part_name"}},
            {"material", {"material_name"}},
            {"instance", {"instance_name", "instance_name1", "instance_name2", "obj_name"}},
            {"step", {"step", "step_name", "steps", "case_names", "task_step_list"}},
            {"cad_operation", {"input_id", "tool_id", "object_id"}},
            {"fea_component",
             {"rp_name", "rp_name1", "rp_name2", "reference_point", "reference_point_name", "obj_name", "loads",
              "parameters"}}};
        auto visit = [&](auto &self, Json &v, const std::string &key, const std::string &parent) -> void
        {
            if (v.is_array())
            {
                for (auto &child : v)
                {
                    self(self, child, key, parent);
                }
                return;
            }
            if (!v.is_object())
            {
                if (v == before && refs.contains(kind) && refs.at(kind).contains(key))
                {
                    v = after;
                }
                return;
            }
            if (kind == "step" && field(v, "type") == "python" && field(v, "source").is_string())
            {
                auto &source = v.at("source").get_ref<std::string &>();
                const auto literals = python_literals(source);
                const auto quoted = Json(after).dump();
                for (auto it = literals.rbegin(); it != literals.rend(); ++it)
                {
                    if (it->value == before)
                    {
                        source.replace(it->start, it->end - it->start, quoted);
                    }
                }
            }
            if (kind == "variable" && key == "objective_function" && v.contains("expression"))
            {
                auto &expr = v.at("expression");
                if (expr.is_string())
                {
                    replace_variable(expr.get_ref<std::string &>(), before, after);
                }
            }
            bool map = (kind == "step" && (key == "step_values" || key == "generated_by")) ||
                       (kind == "variable" && key == "variables") ||
                       (kind == "fea_component" && parent == "step_values");
            if (map && v.contains(before))
            {
                if (!after.empty() && v.contains(after))
                {
                    throw std::invalid_argument("Duplicate name: " + after);
                }
                Json updated = Json::object();
                for (auto &[name, val] : v.items())
                {
                    if (name != before || !after.empty())
                    {
                        updated[name == before ? after : name] = std::move(val);
                    }
                }
                v = std::move(updated);
            }
            if (kind == "instance" && after.empty() && key == "params")
            {
                for (auto &[field, value] : v.items())
                {
                    const auto owner = instance_field(field);
                    if (!owner.empty() && v.contains(owner) && v.at(owner) == before)
                    {
                        value = "";
                    }
                }
            }
            for (auto &[k, child] : v.items())
            {
                self(self, child, k, key);
            }
        };
        visit(visit, doc, "", "");
    }

    void remove_references(Json &doc, const Json &node)
    {
        const auto kind = node.at("kind").get<std::string>();
        const auto id = node.at("name").get<std::string>();
        if (kind == "part" || kind == "material")
        {
            auto &configs = doc.at(module(doc, "updater") / "params" / (kind == "part" ? "geometry" : "materials"));
            configs.erase(std::remove_if(configs.begin(), configs.end(),
                                         [&](const auto &u) { return u.at(kind + "_name") == id; }),
                          configs.end());
            for (const auto &child : node.at("children"))
            {
                if (child.at("kind") == "instance")
                {
                    remove_references(doc, child);
                }
            }
        }
        if (kind == "fea_component")
        {
            const auto filter = [&](Json &list)
            {
                list.erase(std::remove_if(list.begin(), list.end(), [&](const Json &v)
                                          { return v == id || (v.is_array() && !v.empty() && v[0] == id); }),
                           list.end());
            };
            auto &objective = doc.at(module(doc, "objective") / "params");
            const Path variables("/objective_function/variables");
            if (objective.contains(variables))
            {
                for (auto &term : objective.at(variables))
                {
                    if (term.contains("loads"))
                    {
                        filter(term.at("loads"));
                    }
                }
            }
            if (objective.contains("objective_terms"))
            {
                for (auto &term : objective.at("objective_terms"))
                {
                    if (term.value("type", "") == "workspace" && term.contains("inputs"))
                    {
                        auto &inputs = term.at("inputs");
                        for (auto &input : inputs)
                        {
                            filter(input.at("parameters"));
                        }
                        inputs.erase(std::remove_if(inputs.begin(), inputs.end(),
                                                    [](const Json &v) { return v.at("parameters").empty(); }),
                                     inputs.end());
                    }
                }
            }
        }
        rename(doc, kind, id, "");
    }
}
