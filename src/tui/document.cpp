#include "document.h"
#include "utils/platform.h"
#include "utils/workspace_samples.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <format>
#include <map>
#include <regex>
#include <set>

namespace morphopt::tui::task
{
    namespace fs = std::filesystem;
    namespace
    {
        Json defaults(const std::string &family, const std::string &type)
        {
            Json params = Json::object();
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

    Json blank()
    {
        const std::string label = "untitled";
        auto root = make_node("problem", "", label);
        root["children"] = Json::array({make_node("geometry", "", "Geometry"),
                                        make_node("loads", "", "Loads"),
                                        make_node("steps", "", "Load steps"),
                                        make_node("materials", "", "Materials"),
                                        make_node("objective", "", "Objective Function"),
                                        make_node("solver", "", "Solver"),
                                        make_node("updater", "", "Updater")});
        return {{"label", label}, {"result_folder", "outputs/" + label}, {"root", std::move(root)}};
    }

    Json material(const std::string &type, const std::string &model, bool file)
    {
        Json params = defaults("material", type);
        const auto &models = catalog().at("material_parameters");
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

    /// Match the desktop's initial SIMP bounds, before the instance transform.
    void assign_part(const Json &doc, Json &material, const std::string &name)
    {
        material["part_name"] = name;
        material["elementname"] = "";
        if (material.at("type") != "SIMP_BSPFieldMaterials")
        {
            return;
        }
        const bool box = material.contains("bounding_box");
        if (box)
        {
            material["bounding_box"] = Json(6, 0.);
        }
        for (const auto &part : children(doc, "geometry"))
        {
            if (part.at("name") != name)
            {
                continue;
            }
            const auto &p = part.at("params");
            const auto &type = p.at("type");
            if (type == "BoxPart")
            {
                material["elementname"] = "C3D8";
            }
            if (type == "BoundaryPart" || type == "CADPart")
            {
                material["elementname"] = "C3D4";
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
                if (!outer.contains("r0") || !outer.contains("init_location"))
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

    /// Keep expressions attached to their original responses when term indices change.
    void reorder_terms(Json &settings, int from, int to)
    {
        if (!settings.contains("objective_function") || !settings.at("objective_function").contains("expression"))
        {
            return;
        }
        auto &expression = settings.at("objective_function").at("expression");
        const auto text = expression.get<std::string>();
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
            result += index < 0 ? "0" : "term_" + std::to_string(index);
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
                result["params"]["min_distance"] = Json(surfaces, Json(surfaces, 2.5));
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
        const bool mat = target.at("kind") == "material";
        const int count =
            std::ranges::count_if(target.at("children"), [](const Json &n) { return n.at("kind") == "surface"; });
        Json penalties = Json::array();
        for (auto t :
             mat ? std::vector{"MinValue", "MaxValue", "VolFrac"} : std::vector{"Fairness", "Distance", "Cylinder"})
        {
            penalties.push_back(term(t, count));
        }
        if (target.at("params").at("type") == "OffsetBoundaryPart")
        {
            for (auto t : {"InwardCurvatureRadius", "OffsetSurfaceMinThickness"})
            {
                penalties.push_back(term(t));
            }
        }
        return {{mat ? "material_name" : "part_name", target.at("name")},
                {"max_step_iter", 50},
                {"max_step_length", mat ? 1. : .5},
                {"update_strategy", term(mat ? "FixedUpdate" : "AdaptiveShapeUpdate")},
                {"objective_functions", Json::array({term(mat ? "Sensitivity" : "ShapeDerivative")})},
                {"constraints", penalties},
                {mat ? "if_update" : "symmetry_constraints", mat ? Json(true) : Json::array()}};
    }

    Json amplitudes(const Json &doc)
    {
        auto values = Json::object();
        for (const auto &node : children(doc, "loads"))
        {
            const auto &spec = catalog().at("fea_component").at(node.at("params").at("type").get<std::string>());
            for (const auto &v : spec.value("values", Json::array()))
            {
                values[node.at("name").get<std::string>()].push_back(v.at("default"));
            }
        }
        return values;
    }
    std::vector<std::string> names(const Json &doc, const std::string &family)
    {
        std::vector<std::string> result;
        if (family == "step")
        {
            for (const auto &[name, _] : doc.at(module(doc, "steps") / "params" / "step_values").items())
            {
                result.push_back(name);
            }
        }
        else if (family == "instance" || family == "cad_operation")
        {
            for (const auto &part : children(doc, "geometry"))
            {
                for (const auto &item : part.at("children"))
                {
                    if (item.at("kind") == family)
                    {
                        result.push_back(item.at("name"));
                    }
                }
            }
        }
        else
        {
            for (const auto &item : children(doc, family == "part"       ? "geometry"
                                                  : family == "material" ? "materials"
                                                                         : "loads"))
            {
                if (family != "rp" || item.at("params").at("type") == "ReferencePoint")
                {
                    result.push_back(item.at("name"));
                }
            }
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

    int surface_count(const Json &doc, const std::string &part)
    {
        for (const auto &node : children(doc, "geometry"))
        {
            if (node.at("name") == part)
            {
                return std::ranges::count_if(node.at("children"),
                                             [](const Json &n) { return n.at("kind") == "surface"; });
            }
        }
        return 0;
    }

    /// Follow physical surfaces, including both axes of distance matrices. A deleted set must not silently retarget.
    void remap_surfaces(Json &doc, const Json &part, int from, int to)
    {
        const int n = surface_count(doc, part.at("name"));
        std::vector<int> order;
        std::set<std::string> instances;
        for (const auto &node : part.at("children"))
        {
            if (node.at("kind") == "instance")
            {
                instances.insert(node.at("name"));
            }
        }
        for (int i = 0; i < n + (to < 0); ++i)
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
        auto index = [&](int old) { return int(std::ranges::find(order, old) - order.begin()); };
        for (auto &load : doc.at(module(doc, "loads") / "children"))
        {
            auto &p = load.at("params");
            for (auto &[key, value] : p.items())
            {
                if (!key.starts_with("surface_name") && key != "set_nodes_name")
                {
                    continue;
                }
                if (!instances.contains(
                        p.value("instance_name" + (key == "set_nodes_name" ? std::string() : key.substr(12)), "")))
                {
                    continue;
                }
                std::smatch match;
                const auto text = value.get<std::string>();
                if (std::regex_match(text, match, std::regex("surface_([0-9]+)(_.*)")))
                {
                    int i = index(std::stoi(match[1]));
                    value = i < n ? "surface_" + std::to_string(i) + match[2].str() : "";
                }
            }
        }
        for (auto &u : doc.at(module(doc, "updater") / "params" / "geometry"))
        {
            if (u.at("part_name") == part.at("name"))
            {
                for (auto &entry : u.at("constraints"))
                {
                    if (entry.at("type") == "Distance")
                    {
                        auto &d = entry.at("params").at("min_distance");
                        if (!d.is_array())
                        {
                            continue;
                        }
                        Json next(n, Json(n, 2.5));
                        for (int i = 0; i < n; ++i)
                        {
                            for (int j = 0; j < n; ++j)
                            {
                                if (order[i] < int(d.size()) && order[j] < int(d[order[i]].size()))
                                {
                                    next[i][j] = d[order[i]][order[j]];
                                }
                            }
                        }
                        d = std::move(next);
                    }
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
    }

    /// Rename declared references only. Preserve object order because load-case registration is ordered.
    void rename(Json &doc, const std::string &kind, const std::string &before, const std::string &after)
    {
        if (before.empty() || before == after)
        {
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
            if (kind == "variable" && key == "objective_function" && v.contains("expression"))
            {
                auto &expr = v.at("expression");
                if (std::regex_match(before, std::regex("[A-Za-z_][A-Za-z_0-9]*")))
                {
                    expr = std::regex_replace(expr.get<std::string>(), std::regex("\\b" + before + "\\b"),
                                              after.empty() ? "0" : after);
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
            for (auto &[k, child] : v.items())
            {
                self(self, child, k, key);
            }
        };
        visit(visit, doc, "", "");
        if (after.empty() && kind == "step")
        {
            auto &groups = doc.at(module(doc, "solver") / "params" / "task_step_list");
            for (auto &group : groups)
            {
                group.erase(std::remove(group.begin(), group.end(), ""), group.end());
            }
            groups.erase(std::remove_if(groups.begin(), groups.end(), [](const Json &g) { return g.empty(); }),
                         groups.end());
        }
    }

    void workspace_cases(Json &doc, const Path &path)
    {
        auto &term = doc.at(path);
        const auto inputs = term.at("inputs");
        const int dimension = term.at("kind") == "workspace_plane" ? 2 : 3;
        const int order = term.at("gauss_order");
        if (order < 1 || order > 64 || int(inputs.size()) != dimension)
        {
            throw std::invalid_argument(std::format("Expected {} workspace inputs and Gauss order 1–64", dimension));
        }
        auto base = amplitudes(doc);
        std::set<Json> seen;
        for (const auto &input : inputs)
        {
            if (input.at("parameters").empty() || input.at("upper").get<double>() <= 0)
            {
                throw std::invalid_argument("Select a load parameter and a positive limit");
            }
            for (const auto &pair : input.at("parameters"))
            {
                if (!seen.insert(pair).second)
                {
                    throw std::invalid_argument("Repeated load parameter: " + pair.dump());
                }
            }
        }
        auto &steps = doc.at(module(doc, "steps") / "params");
        auto &owners = steps["generated_by"];
        auto &cases = steps.at("step_values");

        std::string owner = term.value("id", "");
        if (owner.empty())
        {
            int seq = 0;
            do
            {
                owner = "workspace_" + std::to_string(++seq);
            } while (std::ranges::find(owners, Json(owner)) != owners.end());
            term["id"] = owner;
        }
        // Preserve samples also used by an independent variable, metric or explicit solver group.
        auto &ids = term["case_names"];
        auto old = std::move(ids);
        ids = Json::array();
        auto uses = [](auto &self, const Json &v, const Json &name) -> bool
        {
            if (!v.is_structured())
            {
                return v == name;
            }
            for (const auto &child : v)
            {
                if (self(self, child, name))
                {
                    return true;
                }
            }
            return false;
        };
        for (const auto &name : old)
        {
            auto key = name.get<std::string>();
            if (owners.contains(key) && owners.at(key) == owner)
            {
                if (!uses(uses, doc.at(module(doc, "objective")), name) &&
                    !uses(uses, doc.at(module(doc, "solver")), name))
                {
                    cases.erase(key);
                }
                owners.erase(key);
            }
        }
        int seq = 0;
        detail::workspace_samples(dimension, order,
                                  [&](const auto &coords)
                                  {
                                      auto loads = base;
                                      for (int i = 0; i < dimension; ++i)
                                      {
                                          for (const auto &pair : inputs[i].at("parameters"))
                                          {
                                              loads.at(pair.at(0).get<std::string>()).at(pair.at(1).get<size_t>()) =
                                                  coords[i] * inputs[i].at("upper").get<double>();
                                          }
                                      }
                                      std::string name;
                                      do
                                      {
                                          name = term.value("name",
                                                            "workspace_" + std::to_string(std::stoi(path.back()) + 1)) +
                                                 "_case_" + std::to_string(++seq);
                                      } while (cases.contains(name));
                                      cases[name] = std::move(loads);
                                      owners[name] = owner;
                                      ids.push_back(name);
                                  });
        term.erase("case_signature");
    }

    std::vector<Path> assets(const Json &doc)
    {
        std::vector<Path> paths;
        auto scan = [&](auto &self, const Json &v, const Path &path) -> void
        {
            if (!v.is_structured())
            {
                return;
            }
            for (const auto &[k, item] : v.items())
            {
                if ((k == "file" || k == "mesh_file" || k == "path_stl") && item.is_string() && item != "")
                {
                    paths.push_back(path / k);
                }
                else
                {
                    self(self, item, path / k);
                }
            }
        };
        scan(scan, doc, Path());
        return paths;
    }

    /// Save a portable definition with relative references to its external inputs.
    Json save(Json doc, const fs::path &base, const fs::path &file)
    {
        const auto paths = assets(doc);
        for (const auto &path : paths)
        {
            const auto source = base / doc.at(path).get<fs::path>();
            if (!fs::is_regular_file(source))
            {
                throw std::runtime_error("Missing asset: " + detail::utf8(source));
            }
        }

        const std::string folder = "morphopt_assets";
        const auto directory = file.parent_path() / folder;
        fs::create_directories(paths.empty() ? file.parent_path() : directory);
        for (const auto &path : paths)
        {
            auto &field = doc.at(path);
            const auto source = base / field.get<fs::path>();
            auto dest = directory / source.filename();
            // Reuse identical inputs and preserve unrelated files with the same name.
            for (int i = 2; fs::exists(dest) && !fs::equivalent(source, dest); ++i)
            {
                std::ifstream a(source, std::ios::binary), b(dest, std::ios::binary);
                if (a && b && fs::is_regular_file(dest) && fs::file_size(source) == fs::file_size(dest) &&
                    std::equal(std::istreambuf_iterator<char>(a), {}, std::istreambuf_iterator<char>(b)))
                {
                    break;
                }
                dest = directory / source.stem();
                dest += "_" + std::to_string(i);
                dest += source.extension();
            }
            if (!fs::exists(dest))
            {
                fs::copy_file(source, dest);
            }
            field = folder + "/" + detail::utf8(dest.filename());
        }
        detail::publish(file, doc.dump(2) + "\n");
        return doc;
    }

    std::vector<std::string> issues(const Json &doc, const fs::path &base, bool zh)
    {
        std::vector<std::string> errors;
        for (auto family : {"geometry", "materials"})
        {
            if (children(doc, family).empty())
            {
                errors.emplace_back(std::string(family) + (zh ? " · 尚未定义" : " · missing definition"));
            }
        }
        const auto &u = doc.at(module(doc, "updater") / "params");
        if (u.at("geometry").empty() && u.at("materials").empty())
        {
            errors.emplace_back(zh ? "更新器 · 未指定设计对象" : "Updater · no design component");
        }
        const auto &o = doc.at(module(doc, "objective") / "params");
        if (o.value("objective_terms", Json::array()).empty() &&
            o.value("objective_function", Json::object()).value("variables", Json::object()).empty())
        {
            errors.emplace_back(zh ? "目标函数 · 尚未定义" : "Objective · no variables");
        }
        if (names(doc, "step").empty())
        {
            errors.emplace_back(zh ? "载荷工况为空" : "No load cases");
        }
        for (const auto &f : assets(doc))
        {
            if (!fs::is_regular_file(base / doc.at(f).get<fs::path>()))
            {
                errors.push_back((zh ? "缺少文件 " : "Missing file ") + doc.at(f).get<std::string>());
            }
        }
        for (const auto &part : children(doc, "geometry"))
        {
            std::string type = part.at("params").at("type");
            if (type.ends_with("BoundaryPart") && !surface_count(doc, part.at("name")))
            {
                errors.push_back(part.at("name").get<std::string>() + (zh ? " · 缺少曲面" : " · no surfaces"));
            }
            for (const auto &node : part.at("children"))
            {
                const auto &p = node.at("params");
                if (p.value("type", "") == "cpgeo_cylinder" && !p.value("fix_end_caps", true) &&
                    p.at("length").get<double>() < 2 * p.at("r0").get<double>())
                {
                    errors.emplace_back(zh ? "自由端盖圆柱总长应至少等于直径"
                                           : "Free-cap cylinder length must cover both hemispheres");
                }
            }
        }
        for (auto moduleName : {"loads", "materials"})
        {
            for (const auto &node : children(doc, moduleName))
            {
                for (const auto &[k, v] : node.at("params").items())
                {
                    if (v.is_string() && v == "" && k != "elementname")
                    {
                        errors.push_back(node.at("name").get<std::string>() + " · " + k +
                                         (zh ? " 未选择" : " is empty"));
                    }
                }
            }
        }
        return errors;
    }
}
