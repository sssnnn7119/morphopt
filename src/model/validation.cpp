#include "validation.h"
#include "python.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <numbers>
#include <regex>

namespace morphopt::model
{
    namespace
    {
        double number(const Json &value, const std::string &key, double fallback = 0.)
        {
            const auto &v = field(value, key);
            return v.is_number() ? v.get<double>() : fallback;
        }

        bool empty_text(const std::string &s)
        {
            return s.find_first_not_of(" \t\n\r") == std::string::npos;
        }

        bool valid_variable(const std::string &name)
        {
            static const std::regex reserved(R"(term_[0-9]+)");
            return valid_identifier(name) && !std::regex_match(name, reserved);
        }

        bool contains(const std::vector<std::string> &values, const std::string &value)
        {
            return std::ranges::find(values, value) != values.end();
        }

        size_t coefficients(const Json &terms)
        {
            if (valid_number(terms))
            {
                return 1;
            }
            return terms.is_array() && std::ranges::all_of(terms, [](const Json &v) { return valid_number(v); })
                       ? terms.size()
                       : 0;
        }

        struct Validation
        {
            const Json &doc;
            const std::filesystem::path &base;
            bool zh;
            const Inspection &host;
            std::vector<Issue> errors;
            const Path geometry = module(doc, "geometry"), loads = module(doc, "loads"), steps = module(doc, "steps"),
                       materials = module(doc, "materials"), solver = module(doc, "solver"),
                       objective = module(doc, "objective"), updater = module(doc, "updater");
            const Json &cases = field(doc.at(steps / "params"), "step_values");
            const Json &updates = doc.at(updater / "params");
            const Json channels = amplitudes(doc);
            const std::vector<std::string> points = names(doc, "rp");
            std::map<std::string, PartSets> sets;
            std::map<std::string, const PartSets *> instances;

            std::string t(const std::string &en, const std::string &cn) const { return zh ? cn : en; }
            std::string label(const Json &item) const { return item.at(zh ? 1 : 0); }
            void report(const Path &owner, const std::string &message) { errors.push_back({owner, message}); }
            void invalid(const Path &path, const std::string &key)
            {
                report(path, t("Invalid value · ", "参数无效 · ") + key);
            }

            void check_cases()
            {
                const auto single = names(doc, "SingleDoFJoint"), spherical = names(doc, "SphericalJoint");
                for (const auto &[id, values] : cases.items())
                {
                    const auto owner = steps / "params" / "step_values" / id;
                    if (empty_text(id))
                    {
                        invalid(owner, "name");
                    }
                    for (const auto &[key, values_for_load] : values.items())
                    {
                        if (!channels.contains(key) || !values_for_load.is_array() ||
                            coefficients(values_for_load) != channels.at(key).size())
                        {
                            invalid(owner, key);
                            continue;
                        }
                        if (contains(single, key) || contains(spherical, key))
                        {
                            if (values_for_load[0] <= 0)
                            {
                                invalid(owner, key + " stiffness");
                            }
                            if (values_for_load.size() > 4 &&
                                std::all_of(values_for_load.begin() + 4, values_for_load.end(),
                                            [](const Json &v) { return v == 0; }))
                            {
                                invalid(owner, key + " direction");
                            }
                        }
                    }
                }
                std::set<std::string> assigned;
                for (const auto &group : field(doc.at(solver / "params"), "task_step_list"))
                {
                    if (!group.is_array())
                    {
                        invalid(solver, "task_step_list");
                        continue;
                    }
                    for (const auto &entry : group)
                    {
                        const auto id = entry.is_string() ? entry.get<std::string>() : "";
                        if (!cases.contains(id) || !assigned.insert(id).second)
                        {
                            invalid(solver, "task_step_list · " + id);
                        }
                    }
                }
            }

            void displacement(const Json &term, const Path &path, bool variable)
            {
                if (!contains(points, text(term, variable ? "reference_point" : "reference_point_name")))
                {
                    report(path, t("Select a reference point", "请选择参考点"));
                }
                if (!cases.contains(text(term, variable ? "step" : "step_name")))
                {
                    report(path, t("Select a load case", "请选择载荷工况"));
                }
                if (!contains({"ux", "uy", "uz", "rx", "ry", "rz"}, text(term, "component")))
                {
                    report(path, t("Select a displacement or rotation component", "请选择位移或转角分量"));
                }
            }

            void python(const Path &path, const std::string &key, const Json &variable)
            {
                const auto function = text(variable, "function");
                const bool named = valid_identifier(function);
                if (!named)
                {
                    invalid(path, key + ".function");
                }
                if (variable.contains("source") == variable.contains("file"))
                {
                    invalid(path, key + ".file / source");
                }
                else if (variable.contains("source") && empty_text(text(variable, "source")))
                {
                    invalid(path, key + ".source");
                }
                else if (named && variable.contains("source"))
                {
                    std::string error;
                    if (host.python)
                    {
                        error = host.python(variable);
                    }
                    else if (!python_signature(text(variable, "source"), function))
                    {
                        error = t("Missing function · ", "缺少函数 · ") + function;
                    }
                    if (!error.empty())
                    {
                        invalid(path, key + " · " + error);
                    }
                }
                std::set<std::string> seen;
                for (const auto &entry : field(variable, "steps"))
                {
                    const auto id = entry.is_string() ? entry.get<std::string>() : "";
                    if (!cases.contains(id) || !seen.insert(id).second)
                    {
                        invalid(path, key + ".steps · " + id);
                    }
                }
                if (seen.empty())
                {
                    report(path, t("A Python variable needs load cases", "Python 变量需要指定工况"));
                }
                std::set<Json> used;
                for (const auto &pair : field(variable, "loads"))
                {
                    if (!valid_channel(channels, pair) || !used.insert(pair).second)
                    {
                        invalid(path, key + ".loads");
                        break;
                    }
                }
            }

            void check_objectives()
            {
                const auto root = objective / "params";
                const auto &settings = doc.at(root);
                const Objectives responses(settings);
                if (responses.entries.empty())
                {
                    report(objective, t("Add an objective", "请添加目标函数"));
                }
                std::vector<std::string> keys;
                for (const auto &[name, path] : responses.entries)
                {
                    keys.push_back(name);
                }
                const auto terms = expression_variables(responses.expression, keys);
                if (!keys.empty() && terms.empty())
                {
                    report(objective,
                           t("Check the expression syntax and include every variable. Sum all restores the default.",
                             "请检查表达式语法，并至少引用每个变量一次。点击“全部相加”可恢复默认表达式。"));
                }
                std::set<std::string> metrics;
                for (size_t i = 0; i < terms.size(); ++i)
                {
                    metrics.insert("objective_" + std::to_string(i));
                }
                const auto &vars = field(field(settings, "objective_function"), "variables");
                for (const auto &[id, v] : vars.items())
                {
                    const auto path = root / "objective_function" / "variables" / id;
                    if (!valid_variable(id))
                    {
                        invalid(path, id + ".name");
                    }
                    if (field(v, "type") == "displacement")
                    {
                        displacement(v, path, true);
                    }
                    else if (field(v, "type") == "python")
                    {
                        python(path, id, v);
                    }
                    else
                    {
                        invalid(path, id + ".type");
                    }
                }
                bool positive = !vars.empty();
                for (const std::string group : {"objective_terms", "metrics_terms"})
                {
                    for (const auto &[i, term] : field(settings, group).items())
                    {
                        const auto path = root / group / i;
                        const auto type = text(term, "type");
                        if (type == "displacement")
                        {
                            displacement(term, path, false);
                        }
                        if (type == "custom" || type == "custom_loss")
                        {
                            report(path,
                                   (group == "metrics_terms" ? t("Legacy Python metric", "旧版 Python 指标")
                                                             : t("Legacy Python objective", "旧版 Python 目标")) +
                                       t(" · Copy the calculation into a Python callback, then remove this entry.",
                                         " · 请将计算迁移到 Python 脚本回调，再删除此项。"));
                        }
                        if (group == "metrics_terms")
                        {
                            auto name = text(term, "name");
                            if (name.empty())
                            {
                                name = i;
                            }
                            if (!metrics.insert(name).second)
                            {
                                report(path, t("Duplicate metric name · ", "指标名称重复 · ") + name);
                            }
                            continue;
                        }
                        const double weight = term.contains("weight") ? number(term, "weight", -1) : 1;
                        if (weight < 0)
                        {
                            invalid(path, "weight");
                        }
                        positive |= weight > 0;
                        if (type == "workspace")
                        {
                            const auto issue = workspace_issue(doc, term, zh);
                            if (!issue.empty())
                            {
                                report(path, issue);
                            }
                        }
                    }
                }
                if (!positive && !field(settings, "objective_terms").empty())
                {
                    invalid(objective, "weight");
                }
            }

            void curvature(const Path &path, const std::string &target, double limit)
            {
                if (limit <= 0)
                {
                    invalid(path, "max_curvature > 0");
                    return;
                }
                for (const auto &[i, part] : children(doc, "geometry").items())
                {
                    if (field(part, "name") != target)
                    {
                        continue;
                    }
                    for (const auto &[j, node] : part.at("children").items())
                    {
                        const auto &p = node.at("params");
                        const double radius = number(p, "r0");
                        if (node.at("kind") != "surface" || field(p, "is_updatable") != true || radius <= 0)
                        {
                            continue;
                        }
                        const bool rounded = field(p, "type") == "cpgeo_cylinder" && field(p, "fix_end_caps") == false;
                        const bool sphere =
                            field(p, "type") == "cpgeo_sphere" || (rounded && number(p, "length") == 2 * radius);
                        const double wave = number(p, "perturbation_L");
                        double value = (sphere ? 2. : 1.) / (radius * radius);
                        if (!sphere && wave > 0)
                        {
                            const double axial = radius * .04 * std::pow(2 * std::numbers::pi / wave, 2);
                            value = 1 / std::pow(radius * 1.04, 2) + axial * axial;
                        }
                        if (rounded)
                        {
                            value = std::max(value, 2. / (radius * radius));
                        }
                        if (value > limit * (1 + 1e-9))
                        {
                            const auto msg = t("Initial curvature exceeds the limit", "初始曲率超过上限") +
                                             std::format(" · {:.6g} > {:.6g}", value, limit);
                            report(path, msg);
                            report(geometry / "children" / i / "children" / j, msg);
                        }
                    }
                }
            }

            void check_updaters()
            {
                for (const std::string group : {"geometry", "materials"})
                {
                    for (const auto &[i, cfg] : field(updates, group).items())
                    {
                        const auto owner = updater / "params" / group / i;
                        const auto &strategy = field(cfg, "update_strategy");
                        const auto type = text(strategy, "type", "FixedUpdate");
                        if (!catalog().at("strategy").contains(type) || (group == "materials" && type != "FixedUpdate"))
                        {
                            invalid(owner, "update_strategy");
                        }
                        if (number(cfg, "max_step_iter", 50) < 1)
                        {
                            invalid(owner, "max_step_iter");
                        }
                        if (number(cfg, "max_step_length", .5) < 0)
                        {
                            invalid(owner, "max_step_length");
                        }
                        if (type == "AdaptiveShapeUpdate")
                        {
                            const auto &p = field(strategy, "params");
                            const double initial = number(p, "initial_tolerance", .05),
                                         final = number(p, "final_tolerance");
                            if (final < 0 || final > initial || initial >= 1. / 3)
                            {
                                invalid(owner, "0 ≤ final_tolerance ≤ initial_tolerance < 1/3");
                            }
                            if (number(p, "weight_change_limit", 10) <= 1)
                            {
                                invalid(owner, "weight_change_limit > 1");
                            }
                            for (const std::string key : {"tightening_increment", "violation_tolerance"})
                            {
                                if (number(p, key, 1) <= 0)
                                {
                                    invalid(owner, key + " > 0");
                                }
                            }
                        }
                        for (const auto &[j, rule] : field(cfg, "constraints").items())
                        {
                            const auto path = owner / "constraints" / j;
                            const auto &p = field(rule, "params");
                            const auto &distance = field(p, "min_distance");
                            if (field(rule, "type") == "OffsetSurfaceMinThickness" && !distance.is_null() &&
                                number(p, "min_distance") <= 0)
                            {
                                invalid(path, "min_distance > 0");
                            }
                            if (field(rule, "type") == "Fairness")
                            {
                                curvature(path, text(cfg, "part_name"), number(p, "max_curvature"));
                            }
                        }
                    }
                }
            }

            const Json &fields(const std::string &family, const std::string &type) const
            {
                return field(field(field(catalog(), family), type), "fields");
            }

            void cad(const Json &part, const Path &path)
            {
                std::set<std::string> known, available;
                for (const auto &[j, entry] : part.at("children").items())
                {
                    if (field(entry, "kind") != "cad_operation")
                    {
                        continue;
                    }
                    const auto target = path / "children" / j;
                    const auto &p = entry.at("params");
                    const auto id = text(p, "operation_id");
                    if (empty_text(id) || !known.insert(id).second)
                    {
                        invalid(target, "operation_id · " + id);
                    }
                    for (const auto &f : fields("cad_operation", text(p, "operation_type")))
                    {
                        const auto key = text(f, "key");
                        if (key.ends_with("_id") && !available.erase(text(p, key)))
                        {
                            report(target,
                                   id +
                                       t(" · Select an unused earlier feature for ", " · 请选择前面尚未使用的特征 · ") +
                                       label(f.at("label")));
                        }
                    }
                    available.insert(id);
                }
                if (known.empty())
                {
                    report(path, t("Add a CAD feature to ", "请添加 CAD 特征 · ") + text(part, "name"));
                }
            }

            void check_geometry()
            {
                for (const auto &[i, part] : children(doc, "geometry").items())
                {
                    const auto path = geometry / "children" / i;
                    const auto name = text(part, "name");
                    const auto &p = part.at("params");
                    const auto type = text(p, "type");
                    const auto count = host.face_counts.find(name);
                    auto &blocks = sets[name];
                    blocks = part_sets(part, field(updates, "geometry"),
                                       count == host.face_counts.end() ? 0 : count->second, host.read_caps, base);
                    if (type == "CADPart")
                    {
                        cad(part, path);
                    }
                    if (type.ends_with("BoundaryPart"))
                    {
                        if (blocks.surfaces.empty())
                        {
                            report(path, t("Add an outer surface to ", "请添加外表面 · ") + name);
                        }
                        else if (type == "OffsetBoundaryPart" && blocks.surfaces.size() == 1)
                        {
                            report(path, t("Add a cavity surface to ", "请添加内腔曲面 · ") + name);
                        }
                        else if (!contains(blocks.surfaces, text(p, "exterior_surface")))
                        {
                            report(path,
                                   t("Select a valid display surface for ", "请选择有效的显示表面集合 · ") + name);
                        }
                    }
                    // Imported meshes can declare arbitrary sets. CAD faces require a geometry inspection.
                    const bool known = type != "INPPart" && (type != "CADPart" || count != host.face_counts.end());
                    bool instantiated = false;
                    for (const auto &node : part.at("children"))
                    {
                        const auto id = text(node, "name");
                        if (field(node, "kind") == "instance" && !id.empty())
                        {
                            instances[id] = known ? &blocks : nullptr;
                            instantiated = true;
                        }
                    }
                    if (!instantiated)
                    {
                        report(path, t("Add an instance to ", "请添加实例 · ") + name);
                    }
                }
            }

            void check_loads()
            {
                for (const auto &[i, load] : children(doc, "loads").items())
                {
                    const auto path = loads / "children" / i;
                    const auto &p = load.at("params");
                    const auto name = text(load, "name");
                    const auto type = text(p, "type");
                    if ((type == "SingleDoFJoint" || type == "SphericalJoint") && !text(p, "rp_name1").empty() &&
                        field(p, "rp_name1") == field(p, "rp_name2"))
                    {
                        report(path, name + t(" · Select two different reference points", " · 请选择两个不同的参考点"));
                    }
                    if (type == "PenaltyDoF")
                    {
                        const auto obj = text(p, "obj_name"), kind = text(p, "obj_type");
                        bool point = kind != "instance" && contains(points, obj);
                        if (!point && (kind == "rp" || !instances.contains(obj)))
                        {
                            report(path, name + t(" · Select a constraint object", " · 请选择约束对象"));
                        }
                        if (!field(p, "s").is_number_integer() || number(p, "s") < 0 || (point && number(p, "s") >= 6))
                        {
                            invalid(path, name + " · s");
                        }
                    }
                    for (const auto &f : fields("fea_component", type))
                    {
                        const auto key = text(f, "key");
                        if (field(f, "type") == "dofs")
                        {
                            const auto &indices = p.contains(key) ? p.at(key) : field(f, "default");
                            const auto limit = number(f, "size", 6);
                            if (!indices.is_array() || indices.empty() ||
                                std::ranges::any_of(indices, [limit](const Json &v)
                                                    { return !v.is_number_integer() || v < 0 || v >= limit; }))
                            {
                                report(path, name + " · " + label(f.at("help")));
                            }
                        }
                        const auto ref = instance_field(key);
                        if (ref.empty())
                        {
                            continue;
                        }
                        const auto id = text(p, ref), value = text(p, key), caption = label(f.at("label"));
                        const auto it = instances.find(id);
                        if (it == instances.end())
                        {
                            report(path, name + t(" · Select an instance for ", " · 请选择实例 · ") + caption);
                        }
                        else if (empty_text(value))
                        {
                            report(path, name + t(" · Select ", " · 请选择") + caption);
                        }
                        else if (it->second && !contains(it->second->for_field(key), value))
                        {
                            report(path, name + " · " + id + " · " + value +
                                             t(" does not exist. Select again · ", " 不存在，请重新选择") + caption);
                        }
                    }
                }
            }

            void check_material(const Json &p, const Path &path, const std::string &name)
            {
                const auto part = text(p, "part_name"), block = text(p, "elementname");
                if (!block.empty() && sets.contains(part) && !sets.at(part).elements.empty() &&
                    !contains(sets.at(part).elements, block))
                {
                    report(path, name + t(" · Select an element block on ", " · 请选择单元集 · ") + part);
                }
                const auto model = text(p, "material_model");
                if (!catalog().at("material_parameters").contains(model))
                {
                    invalid(path, "material_model · " + model);
                }
                if (model == "Ogden" &&
                    (!coefficients(field(p, "mu")) || coefficients(field(p, "mu")) != coefficients(field(p, "alpha"))))
                {
                    report(path, t("Ogden requires one modulus μ for each exponent α.",
                                   "Ogden 模型的剪切模量 μ 和指数 α 必须非空且一一对应。"));
                }
                if (field(p, "type") != "SIMP_BSPFieldMaterials")
                {
                    return;
                }
                if (empty_text(block))
                {
                    report(path, t("Select an element block for SIMP material ", "请选择 SIMP 材料的单元集 · ") + name);
                }
                if (p.contains("file"))
                {
                    return;
                }
                const auto &box = field(p, "bounding_box");
                const auto spacing = number(p, "simp_field_resolution"), degree = number(p, "degree");
                bool valid = coefficients(box) == 6 && spacing > 0 && degree > 0;
                for (int i = 0; valid && i < 6; i += 2)
                {
                    valid = (box[i + 1].get<double>() - box[i].get<double>()) / spacing >= degree;
                }
                if (!valid)
                {
                    report(path, t("Check the SIMP bounds and field spacing. Each span must cover at least the spline "
                                   "degree times the spacing. Use Fit to part to reset the bounds.",
                                   "请检查 SIMP 设计域范围和密度场分辨率。各方向跨度至少应为 B "
                                   "样条次数与分辨率的乘积。可点击“按部件范围填充”重设范围。"));
                }
            }

            void visit(const Json &v, const Path &path, Path owner)
            {
                if (field(v, "type") == "python")
                {
                    owner = path;
                }
                if (v.contains("kind") && v.contains("params"))
                {
                    owner = path;
                    const auto &p = v.at("params");
                    const auto kind = text(v, "kind"), type = text(p, "type", text(p, "operation_type", kind));
                    if (type == "cpgeo_cylinder" && field(p, "fix_end_caps") == false &&
                        number(p, "length") < 2 * number(p, "r0"))
                    {
                        report(path, t("Free ends require a total length at least equal to the diameter. Increase the "
                                       "length or reduce the radius.",
                                       "自由端盖圆柱的总长须大于或等于直径。请增大长度或减小半径。"));
                    }
                    if (kind == "material")
                    {
                        check_material(p, path, text(v, "name"));
                    }
                    for (const auto &f : fields(kind, type))
                    {
                        const auto key = text(f, "key"), widget = text(f, "type");
                        if (key == "mu" && field(p, "material_model") == "Ogden")
                        {
                            // check_material validates the paired modulus and exponent arrays.
                            continue;
                        }
                        if ((widget == "int" || widget == "float") && p.contains(key) && !field(p, key).is_null() &&
                            !valid_number(p.at(key), f))
                        {
                            invalid(path, label(f.at("label")));
                        }
                        else if ((widget == "vec3" || widget == "vec6") &&
                                 !(key == "bounding_box" && p.contains("file")) &&
                                 coefficients(field(p, key)) != std::stoul(widget.substr(3)))
                        {
                            invalid(path, label(f.at("label")));
                        }
                        else if (kind == "surface" && (key == "r0" || key == "length") && number(p, key) <= 0)
                        {
                            invalid(path, label(f.at("label")) + " > 0");
                        }
                    }
                }
                for (const auto &[key, value] : v.items())
                {
                    if (value.is_structured())
                    {
                        visit(value, path / key, owner);
                    }
                    if (!value.is_string())
                    {
                        continue;
                    }
                    const auto &id = value.get_ref<const std::string &>();
                    if (key == "path_stl" || key == "mesh_file" || key == "file")
                    {
                        std::error_code ec;
                        if (!std::filesystem::is_regular_file(base / value.get<std::filesystem::path>(), ec))
                        {
                            report(owner, t("Missing asset · ", "缺少资产 · ") + id);
                        }
                        else if (host.initial_design &&
                                 contains({"SIMP_BSPFieldMaterials", "bsp_file", "cpgeo_file"}, text(v, "type")))
                        {
                            const auto error = host.initial_design(v);
                            if (!error.empty())
                            {
                                report(owner, t("Invalid initial design · ", "初始解读取失败 · ") + error);
                            }
                        }
                    }
                    if ((key == "part_name" && !sets.contains(id)) ||
                        (key == "material_name" && !contains(names(doc, "material"), id)) ||
                        (key.starts_with("rp_name") && !contains(points, id)))
                    {
                        report(owner, t("Missing reference · ", "引用不存在 · ") + key + " · " + id);
                    }
                }
            }

            void run()
            {
                if (empty_text(text(doc, "label")))
                {
                    report(Path("/root"), t("Empty task label", "任务名称为空"));
                }
                if (children(doc, "geometry").empty())
                {
                    report(geometry, t("Add a part", "请添加部件"));
                }
                if (cases.empty())
                {
                    report(steps, t("Add a load case", "请添加载荷工况"));
                }
                if (children(doc, "materials").empty())
                {
                    report(materials, t("Add a material", "请添加材料"));
                }
                if (field(updates, "geometry").empty() && field(updates, "materials").empty())
                {
                    report(updater, t("Add an updater", "请添加子优化器"));
                }
                check_cases();
                check_objectives();
                check_updaters();
                check_geometry();
                check_loads();
                visit(doc, Path(), Path("/root"));
            }
        };
    }

    bool valid_number(const Json &value, const Json &spec)
    {
        if (!value.is_number())
        {
            return false;
        }
        const double number = value.get<double>();
        return std::isfinite(number) && (field(spec, "type") != "int" || std::trunc(number) == number) &&
               (!spec.contains("minimum") || value >= spec.at("minimum")) &&
               (!spec.contains("maximum") || value <= spec.at("maximum"));
    }

    bool valid_identifier(const std::string &name)
    {
        static const std::regex identifier(R"(^[A-Za-z_]\w*$)");
        return std::regex_match(name, identifier);
    }

    bool available_name(const Json &doc, const std::string &family, const std::string &name)
    {
        if (empty_text(name) || (family == "variable" && !valid_variable(name)))
        {
            return false;
        }
        return std::ranges::none_of(names(doc, family),
                                    [&](const std::string &used)
                                    {
                                        return std::ranges::equal(name, used, [](unsigned char a, unsigned char b)
                                                                  { return std::tolower(a) == std::tolower(b); });
                                    });
    }

    std::string snippet_issue(const Json &doc, const Json &snippet, const Json &values, bool zh)
    {
        for (const auto &param : snippet.at("params"))
        {
            const auto &v = field(values, text(param, "key"));
            if (v.is_null() || (v.is_string() && empty_text(v.get<std::string>())))
            {
                return (zh ? "请选择" : "Select ") + param.at("label").at(zh ? 1 : 0).get<std::string>() +
                       (zh ? "。" : ".");
            }
        }
        if (text(snippet, "key").starts_with("jacobian_"))
        {
            const auto point = text(values, "reference_point_name");
            const auto force = text(values, "force_load_name");
            const auto moment = text(values, "moment_load_name");
            if (!contains(names(doc, "ReferencePoint"), point) || !contains(names(doc, "ConcentratedForce"), force) ||
                !contains(names(doc, "ConcentratedMoment"), moment))
            {
                return zh ? "雅可比模板必须选择当前模型中已定义的参考点、集中力和集中力矩。"
                          : "Choose a reference point, concentrated force and concentrated moment defined in this "
                            "model.";
            }
            for (const auto &load : children(doc, "loads"))
            {
                if ((field(load, "name") == force || field(load, "name") == moment) &&
                    field(field(load, "params"), "rp_name") != point)
                {
                    return zh ? "集中力、集中力矩和所选参考点必须完全一致，当前选择不能插入。"
                              : "The force and moment must use the selected reference point.";
                }
            }
        }
        return {};
    }

    std::vector<Issue> issues(const Json &doc, const std::filesystem::path &base, bool zh, const Inspection &inspection)
    {
        Validation validation{doc, base, zh, inspection};
        validation.run();
        return std::move(validation.errors);
    }
}
