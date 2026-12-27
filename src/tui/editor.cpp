#include "editor.h"
#include "style.h"
#include "utils/platform.h"
#include <ftxui/component/component.hpp>
#include <fstream>
#include <map>
#include <regex>

namespace morphopt::tui
{
    namespace fs = std::filesystem;
    using detail::utf8;
    namespace
    {
        const std::array<std::string, 8> modules = {"problem",   "geometry",  "loads",  "steps",
                                                    "materials", "objective", "solver", "updater"};
        std::string show(const Json &v)
        {
            if (v.is_string())
            {
                return v.get<std::string>();
            }
            if (v.is_object())
            {
                for (auto field : {"type", "part_name", "material_name"})
                {
                    if (v.contains(field) && v.at(field).is_string())
                    {
                        return v.at(field);
                    }
                }
                return std::to_string(v.size());
            }
            if (v.is_array() && v.size() > 6)
            {
                return std::format("[{}]", v.size());
            }
            return v.dump();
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
        std::string family_of(const std::string &type)
        {
            for (const auto &[family, spec] : task::catalog().at("ordered").items())
            {
                if (task::catalog().at(family).contains(type))
                {
                    return family;
                }
            }
            return "";
        }
        std::string tail(const Path &p)
        {
            return p.empty() ? "" : p.back();
        }
        bool contains(const std::vector<std::string> &names, const std::string &value)
        {
            return std::ranges::find(names, value) != names.end();
        }
    }
    Editor::Editor(bool chinese, File directory, File file, bool copy)
        : zh(chinese), base(std::move(directory)), source(copy ? File() : file)
    {
        if (file.empty())
        {
            doc = task::blank();
        }
        else
        {
            base = file.parent_path();
            doc = Json::parse(std::ifstream(file));
        }
        if (copy)
        {
            archive = file;
            message = tr("归档副本 · 请另存为新任务", "Archive copy · Save as a new task");
        }
        else
        {
            baseline = doc;
        }
        select(0);
    }

    std::string Editor::local(const Json &item, const char *key, const std::string &fallback) const
    {
        if (item.contains(key) && item.at(key).is_array() && item.at(key).size() == 2)
        {
            return item.at(key)[zh ? 1 : 0];
        }
        return fallback;
    }
    std::string Editor::heading(int i) const
    {
        static const std::array labels = {"任务设置", "几何部件",   "载荷与边界条件", "载荷工况",
                                          "材料",     "目标与指标", "求解器",         "设计更新器"};
        static const std::array english = {"Task settings", "Geometry",       "Loads & BCs",
                                           "Load cases",    "Materials",      "Objective & metrics",
                                           "Solver",        "Design updaters"};
        return tr(labels[i], english[i]);
    }
    void Editor::select(int i, bool focusModules)
    {
        sidebar = focusModules;
        section = i;
        levels = {{i ? task::module(doc, modules[i]) : Path(), heading(i)}};
        rebuild();
    }
    void Editor::action(std::string title, std::string key, Path pos)
    {
        rows.push_back({std::move(pos), std::move(title), {}, {}, std::move(key)});
    }
    void Editor::addition(std::string title, std::string key, Path pos)
    {
        action(std::move(title), std::move(key), std::move(pos));
        rows.back().inserts = true;
    }
    void Editor::field(Path pos, std::string title, Json spec, bool removable)
    {
        const auto &value = doc.at(pos);
        std::string text = show(value);
        if (value.is_boolean())
        {
            text = value.get<bool>() ? tr("是", "Yes") : tr("否", "No");
        }
        if (value.is_object() && value.contains("params") && value.contains("kind"))
        {
            const auto &params = value.at("params");
            text = params.value("type", params.value("operation_type", value.value("kind", "")));
        }
        if (title.empty())
        {
            title = local(spec, "label", pos.back());
        }
        rows.push_back({pos, title, text, local(spec, "help"), "", spec, removable});
    }

    void Editor::rebuild()
    {
        auto &level = levels.back();
        const auto &path = level.path;
        const auto &v = doc.at(path);
        rows.clear();
        auto params = [&](Path root, const std::string &family, const std::string &type)
        {
            const auto &p = doc.at(root);
            Json specs = Json::object();
            if (task::catalog().contains(family) && task::catalog().at(family).contains(type))
            {
                for (const auto &f : task::catalog().at(family).at(type).at("fields"))
                {
                    specs[f.at("key").get<std::string>()] = f;
                }
            }
            for (const auto &[k, val] : p.items())
            {
                if (k == "type" || k == "operation_type" || k == "operation_id" || k == "generated_by" || k == "data")
                {
                    continue;
                }
                field(root / k, {}, specs.value(k, Json::object()));
            }
        };
        if (wizard() && v.is_object())
        {
            wizard_rows(path, v);
        }
        else if (path.empty())
        {
            field(path / "label", tr("任务名称", "Task name"));
            field(path / "result_folder", tr("结果目录", "Result directory"));
            if (!doc.at("root").at("params").empty())
            {
                field(Path("/root/params"), tr("模型参数", "Model parameters"));
            }
            action(tr("文件资产", "File assets"), "assets", path);
            action(tr("模型问题", "Model issues"), "issues", path);
            action(tr("查看与编辑任务源码", "View / edit .morph source"), "json", path);
            action(tr("进入总览", "Open overview"), "overview", path);
            action(tr("保存", "Save"), "save", path);
            action(tr("另存为", "Save as"), "save_as", path);
        }
        else if (v.is_object() && v.contains("children") && v.contains("kind"))
        {
            const auto family = v.at("kind").get<std::string>();
            const auto &p = v.at("params");
            const auto type = p.value("type", p.value("operation_type", family));
            if (family != "surface" && levels.size() > 1)
            {
                field(path / "name", tr("名称", "Name"));
            }
            const auto root = path / "params";
            if (family == "objective")
            {
                auto response = [&](const Path &pos, const std::string &title)
                {
                    field(root / pos, title, Json::object(), true);
                    auto &row = rows.back();
                    const auto &entry = p.at(pos);
                    if (row.value == "displacement")
                    {
                        row.value = entry.value("reference_point_name", entry.value("reference_point", "")) + " · " +
                                    entry.value("component", "") + " · " +
                                    entry.value("step_name", entry.value("step", ""));
                    }
                    else if (row.value == "workspace")
                    {
                        row.value = tr("工作空间", "Workspace") + " · " + entry.value("reference_point_name", "");
                    }
                    else if (row.value == "python")
                    {
                        row.value = "Python · " + entry.value("function", "");
                    }
                };
                const task::Objectives objectives(p);
                action(tr("目标表达式", "Expression"), "expression", root);
                rows.back().value = objectives.expression;
                for (const auto &[name, pos] : objectives.entries)
                {
                    response(pos, name);
                }
                addition(tr("添加目标", "Add objective"), "objective", root);
                rows.back().help = tr("目标参与表达式计算，新增目标默认与原表达式相加。",
                                      "New objectives are added to the current expression.");
                if (p.contains("metrics_terms"))
                {
                    for (const auto &[i, metric] : p.at("metrics_terms").items())
                    {
                        const auto name = metric.value("name", "");
                        response(Path("/metrics_terms") / i, tr("指标 ", "Metric ") + (name.empty() ? i : name));
                    }
                }
                addition(tr("添加指标", "Add metric"), "metric", root);
                rows.back().help =
                    tr("指标仅记录在迭代历史中。", "Metrics are recorded in the iteration history only.");
            }
            else if (family == "steps")
            {
                auto pos = root / "step_values";
                for (const auto &[name, values] : doc.at(pos).items())
                {
                    field(pos / name, name, Json::object(), true);
                }
                addition(tr("添加工况", "Add load case"), "step", pos);
            }
            else if (family == "updater")
            {
                for (std::string group : {"geometry", "materials"})
                {
                    if (p.contains(group))
                    {
                        for (const auto &[i, item] : p.at(group).items())
                        {
                            field(root / group / i, item.value("part_name", item.value("material_name", i)),
                                  Json::object(), true);
                        }
                    }
                    addition(group == "geometry" ? tr("添加几何更新器", "Add geometry updater")
                                                 : tr("添加材料更新器", "Add material updater"),
                             "updater", root / group);
                }
            }
            else
            {
                params(root, family, type);
                int surfaceIndex = 0;
                for (const auto &[i, item] : v.at("children").items())
                {
                    auto name = item.at("kind") == "surface" ? "surface_" + std::to_string(surfaceIndex++)
                                                             : item.value("name", i);
                    field(path / "children" / i, name, Json::object(), true);
                }
                if (family == "geometry")
                {
                    addition(tr("添加部件", "Add part"), "part", path / "children");
                }
                else if (family == "materials")
                {
                    addition(tr("添加材料", "Add material"), "material", path / "children");
                }
                else if (family == "loads")
                {
                    addition(tr("添加载荷或边界条件", "Add load or boundary condition"), "fea_component",
                             path / "children");
                }
                else if (family == "part")
                {
                    addition(tr("添加实例", "Add instance"), "instance", path / "children");
                }
                if (type.ends_with("BoundaryPart"))
                {
                    addition(tr("添加曲面", "Add surface"), "surface", path / "children");
                }
                if (type == "CADPart")
                {
                    addition(tr("添加 CAD 操作", "Add CAD operation"), "cad_operation", path / "children");
                }
                if (type == "SIMP_BSPFieldMaterials")
                {
                    action(p.contains("file") ? tr("切换到包围盒", "Use bounding box")
                                              : tr("从文件初始化", "Use initial field file"),
                           "simp", root);
                }
            }
        }
        else if (v.is_array())
        {
            const auto key = path.back();
            const auto group = tail(path.parent_pointer());
            Json values = Json::array();
            if (group == "step_values" || group == "loads_override")
            {
                for (const auto &load : doc.at(task::module(doc, "loads") / "children"))
                {
                    if (load.at("name") == key)
                    {
                        values = task::catalog()
                                     .at("fea_component")
                                     .at(load.at("params").at("type").get<std::string>())
                                     .value("values", Json::array());
                    }
                }
            }
            const bool fixed = key == "pressure_channels" || key == "workspace_channels" || !values.empty() ||
                               key == "bounding_box" || key == "translation" || key == "rotation" || key == "center" ||
                               key == "rp_location" || key == "init_location" || key == "min_distance" ||
                               group == "min_distance" || group == "parameters" || group == "loads";
            for (size_t i = 0; i < v.size(); ++i)
            {
                auto title = std::to_string(i);
                if (i < values.size())
                {
                    title = local(values[i], "label", title);
                }
                else if (key == "bounding_box" && i < 6)
                {
                    title = std::array{"X min", "X max", "Y min", "Y max", "Z min", "Z max"}[i];
                }
                else if ((key == "translation" || key == "rotation" || key == "center" || key == "rp_location" ||
                          key == "init_location") &&
                         i < 3)
                {
                    title = std::string(1, char('X' + i));
                }
                else if (key == "task_step_list")
                {
                    title = tr("进程组 ", "Process group ") + std::to_string(i + 1);
                }
                else if (key == "min_distance")
                {
                    title = "surface_" + std::to_string(i);
                }
                field(path / i, title, i < values.size() ? values[i] : Json::object(), !fixed);
            }
            if (!fixed)
            {
                addition(tr("添加一项", "Add item"), "array", path);
            }
        }
        else if (v.is_object())
        {
            const auto group = tail(path.parent_pointer());
            const bool loadCase = group == "step_values";
            const auto type = loadCase ? std::string() : v.value("type", "");
            if (group == "step_values" || group == "variables")
            {
                action(tr("重命名 ", "Rename ") + path.back(), "rename", path);
            }
            if (path.back() == "update_strategy")
            {
                action(tr("更换策略", "Change strategy"), "strategy", path);
            }
            if (type == "workspace")
            {
                action(tr("生成高斯点工况", "Generate Gauss cases"), "workspace", path);
            }
            for (const auto &[key, value] : v.items())
            {
                if (loadCase)
                {
                    field(path / key, key, Json::object(), true);
                    continue;
                }
                if (key == "type" || key == "id" || key == "case_signature" ||
                    (key == "target" && type == "displacement" && v.value("direction", "target") != "target"))
                {
                    continue;
                }
                if (key == "params")
                {
                    params(path / key, family_of(type), type);
                }
                else if (group == "variables" || group == "objective_terms" || group == "metrics_terms")
                {
                    static const std::map<std::string, std::pair<const char *, const char *>> labels = {
                        {"step", {"工况", "Load case"}},
                        {"step_name", {"工况", "Load case"}},
                        {"reference_point", {"参考点", "Reference point"}},
                        {"reference_point_name", {"参考点", "Reference point"}},
                        {"component", {"位移 / 转角分量", "Displacement / rotation"}},
                        {"direction", {"优化方式", "Optimization mode"}},
                        {"target", {"目标值", "Target"}},
                        {"weight", {"权重", "Weight"}},
                        {"name", {"指标名称", "Metric name"}},
                        {"steps", {"工况", "Load cases"}},
                        {"loads", {"雅可比矩阵列", "Jacobian columns"}},
                        {"function", {"函数名", "Function"}},
                        {"source", {"函数源码", "Source"}},
                        {"file", {"脚本路径", "Script file"}},
                        {"kind", {"工作空间类型", "Workspace type"}},
                        {"inputs", {"载荷输入", "Load inputs"}},
                        {"gauss_order", {"高斯点数", "Gauss points"}},
                        {"normalization", {"归一化尺度", "Normalization"}},
                        {"case_names", {"高斯点工况", "Gauss cases"}}};
                    const auto label = labels.find(key);
                    field(path / key, label == labels.end() ? key : tr(label->second.first, label->second.second));
                }
                else
                {
                    field(path / key);
                }
            }
            if (loadCase)
            {
                const auto values = task::amplitudes(doc);
                for (const auto &[name, _] : values.items())
                {
                    if (!v.contains(name))
                    {
                        addition(tr("添加载荷 ", "Enable load ") + name, "enable", path / name);
                    }
                }
            }
            if (type == "python" && v.contains("source"))
            {
                action(tr("用模板替换函数…", "Replace function from template…"), "snippet", path);
            }
            if (type == "python")
            {
                action(v.contains("file") ? tr("载入源代码", "Load inline source")
                                          : tr("引用 Python 文件", "Use Python file"),
                       "python", path);
            }
        }
        level.cursor = std::clamp(level.cursor, 0, std::max(0, int(rows.size()) - 1));
    }

    void Editor::change(const std::function<void()> &edit)
    {
        Revision before{doc, levels, section};
        try
        {
            edit();
            if (wizard())
            {
                sync_pressures();
            }
            rebuild();
        }
        catch (...)
        {
            doc = std::move(before.doc);
            levels = std::move(before.levels);
            section = before.section;
            rebuild();
            throw;
        }
        undo.push_back(std::move(before));
        if (undo.size() > 100)
        {
            undo.pop_front();
        }
        redo.clear();
    }
    void Editor::restore(bool forward)
    {
        auto &src = forward ? redo : undo;
        if (src.empty())
        {
            return;
        }
        (forward ? undo : redo).push_back({std::move(doc), std::move(levels), section});
        auto revision = std::move(src.back());
        src.pop_back();
        doc = std::move(revision.doc);
        levels = std::move(revision.levels);
        sidebar = false;
        section = revision.section;
        rebuild();
    }
    void Editor::choose(std::string title, std::vector<std::string> labels, std::function<void(int)> action,
                        int current)
    {
        if (labels.empty())
        {
            throw std::invalid_argument(tr("请先定义可用对象", "Define an eligible object first"));
        }
        caption = std::move(title);
        choices = std::move(labels);
        choice = std::clamp(current, 0, int(choices.size()) - 1);
        pick = std::move(action);
    }
    void Editor::prompt(std::string title, std::string value, std::function<void(std::string)> action, bool multi)
    {
        caption = std::move(title);
        buffer = std::move(value);
        multiline = multi;
        accept = std::move(action);
        caret = multi ? 0 : int(buffer.size());
        replace = !multi;
        auto opt = InputOption::Default();
        opt.multiline = multi;
        opt.cursor_position = &caret;
        inputBox = Input(&buffer, "", opt);
    }

    void Editor::activate(Row row)
    {
        if (!row.action.empty())
        {
            run_action(row);
            return;
        }
        const auto &v = doc.at(row.path);
        if (v.is_structured())
        {
            levels.push_back({row.path, row.title});
            rebuild();
        }
        else if (v.is_boolean())
        {
            assign(row, !v.get<bool>());
        }
        else
        {
            edit(row);
        }
    }

    void Editor::run_action(const Row &r)
    {
        const auto path = r.path;
        const auto kind = r.action;
        if (kind == "generate")
        {
            generate();
            return;
        }
        if (kind == "assets" || kind == "issues")
        {
            auto items = kind == "issues" ? task::issues(doc, base, zh) : std::vector<std::string>();
            if (kind == "assets")
            {
                for (const auto &asset : task::assets(doc))
                {
                    items.push_back(asset.to_string() + "  " + show(doc.at(asset)));
                }
            }
            if (items.empty())
            {
                items.emplace_back(kind == "assets" ? tr("无外部资产", "No external assets")
                                                    : tr("初步检查通过。保存后按 C 运行内核检查。",
                                                         "Basic checks passed. Save and press C for engine checks."));
            }
            choose(r.title, items, [](int) {});
        }
        else if (kind == "json")
        {
            edit(r, true);
        }
        else if (kind == "save" || kind == "save_as")
        {
            write(kind == "save_as" ? SaveMode::copy : SaveMode::current);
        }
        else if (kind == "overview")
        {
            write(SaveMode::overview);
        }
        else if (kind == "expression")
        {
            expression(path);
        }
        else if (kind == "enable")
        {
            change([&] { doc[path] = task::amplitudes(doc).at(path.back()); });
        }
        else if (kind == "snippet")
        {
            std::vector<std::string> labels;
            for (const auto &item : task::catalog().at("snippets").at("items"))
            {
                labels.push_back(local(item, "label"));
            }
            choose(r.title, labels, [this, path](int i)
                   { snippet(path, task::catalog().at("snippets").at("items").at(i), Json::object()); });
        }
        else if (kind == "rename")
        {
            prompt(r.title, path.back(),
                   [this, path](std::string value)
                   {
                       bool variable = path.parent_pointer().back() == "variables";
                       if (value.empty() ||
                           (variable && (!std::regex_match(value, std::regex("[a-zA-Z_][a-zA-Z_0-9]*")) ||
                                         std::regex_match(value, std::regex("term_[0-9]+")))))
                       {
                           throw std::invalid_argument("Invalid name");
                       }
                       change(
                           [&]
                           {
                               task::rename(doc, variable ? "variable" : "step", path.back(), value);
                               levels.back().path = path.parent_pointer() / value;
                               levels.back().title = value;
                           });
                   });
        }
        else if (kind == "step")
        {
            prompt(r.title, unique_name(task::names(doc, "step"), "load_case_"),
                   [this, path](std::string name)
                   {
                       if (name.empty() || doc.at(path).contains(name))
                       {
                           throw std::invalid_argument("Expected a unique case name");
                       }
                       change([&] { doc.at(path)[name] = task::amplitudes(doc); });
                   });
        }
        else if (kind == "workspace")
        {
            change([&] { task::workspace_cases(doc, path); });
            message = std::to_string(doc.at(path / "case_names").size()) + tr(" 个工况已生成", " cases generated");
        }
        else if (kind == "python")
        {
            change(
                [&]
                {
                    auto &v = doc.at(path);
                    if (v.contains("file"))
                    {
                        std::ifstream input(base / v.at("file").get<fs::path>());
                        if (!input)
                        {
                            throw std::runtime_error("Cannot open Python source");
                        }
                        v["source"] = std::string(std::istreambuf_iterator<char>(input), {});
                        v.erase("file");
                    }
                    else
                    {
                        v.erase("source");
                        v["file"] = "";
                    }
                });
        }
        else if (kind == "simp")
        {
            change(
                [&]
                {
                    auto &p = doc.at(path);
                    auto updated = task::material(p.at("type"), p.at("material_model"), !p.contains("file"));
                    for (auto &[k, v] : updated.items())
                    {
                        if (p.contains(k))
                        {
                            v = p.at(k);
                        }
                    }
                    if (updated.contains("bounding_box"))
                    {
                        task::assign_part(doc, updated, p.at("part_name"));
                    }
                    p = updated;
                });
        }
        else if (kind == "updater")
        {
            bool mat = path.back() == "materials";
            std::vector<Json> targets;
            std::vector<std::string> labels;
            for (const auto &n : doc.at(task::module(doc, path.back()) / "children"))
            {
                std::string type = n.at("params").at("type");
                if (!(mat ? type == "SIMP_BSPFieldMaterials" : type.ends_with("BoundaryPart")))
                {
                    continue;
                }
                if (doc.contains(path) &&
                    std::ranges::any_of(doc.at(path), [&](const Json &u)
                                        { return u.at(mat ? "material_name" : "part_name") == n.at("name"); }))
                {
                    continue;
                }
                labels.push_back(n.at("name"));
                targets.push_back(n);
            }
            choose(r.title, labels,
                   [this, path, targets](int i) { change([&] { doc[path].push_back(task::updater(targets[i])); }); });
        }
        else if (kind == "objective")
        {
            choose(r.title,
                   {tr("参考点位移 / 转角", "Reference point displacement / rotation"), tr("工作空间", "Workspace"),
                    tr("Python 内联函数", "Inline Python"), tr("Python 文件", "Python file")},
                   [this, path](int i)
                   {
                       constexpr std::array types = {"displacement", "workspace", "source", "file"};
                       add_response(path, types[i]);
                   });
        }
        else if (kind == "metric")
        {
            add_response(path, "metric");
        }
        else if (kind == "array" || kind == "strategy")
        {
            const auto k = path.back();
            const auto parent = path.parent_pointer();
            auto append = [this, path](Json v) { change([&] { doc.at(path).push_back(std::move(v)); }); };
            if (wizard() && (k == "layers" || k == "objectives"))
            {
                append(wizard_item(k));
            }
            else if (k == "constraints" || k == "objective_functions" || k == "symmetry_constraints" ||
                     kind == "strategy")
            {
                std::string family = k == "constraints"           ? "penalty_term"
                                     : k == "objective_functions" ? "objective_term"
                                     : kind == "strategy"         ? "strategy"
                                                                  : "surface_constraint";
                auto &up = doc.at(parent);
                const bool mat = up.contains("material_name");
                const auto part = up.value("part_name", "");
                std::vector<std::string> keys, labels;
                for (const auto &item : task::catalog().at("ordered").at(family).at("keys"))
                {
                    const std::string type = item;
                    if (family == "strategy" && mat && type != "FixedUpdate")
                    {
                        continue;
                    }
                    if (family == "objective_term" &&
                        mat != (type.find("Sensitivity") != std::string::npos || type == "DensityFieldMinimize"))
                    {
                        continue;
                    }
                    if (family == "penalty_term" &&
                        mat != (type == "VolFrac" || type == "MinValue" || type == "MaxValue"))
                    {
                        continue;
                    }
                    keys.push_back(type);
                    labels.push_back(local(task::catalog().at(family).at(type), "label", type) + "  [" + type + "]");
                }
                choose(r.title, labels,
                       [this, path, kind, part, keys](int i)
                       {
                           auto value = task::term(keys[i], task::surface_count(doc, part));
                           change(
                               [&]
                               {
                                   if (kind == "strategy")
                                   {
                                       doc.at(path) = value;
                                   }
                                   else
                                   {
                                       doc.at(path).push_back(value);
                                   }
                               });
                       });
            }
            else if (k == "steps" || k == "task_step_list" || tail(parent) == "task_step_list")
            {
                auto names = task::names(doc, "step");
                const auto &items = doc.at(tail(parent) == "task_step_list" ? parent : path);
                std::erase_if(names,
                              [&](const auto &name)
                              {
                                  for (const auto &v : items)
                                  {
                                      if (v == name || (v.is_array() && std::ranges::find(v, Json(name)) != v.end()))
                                      {
                                          return true;
                                      }
                                  }
                                  return false;
                              });
                choose(r.title, names, [names, append, k](int i)
                       { append(k == "task_step_list" ? Json::array({names[i]}) : Json(names[i])); });
            }
            else if (k == "loads" || k == "inputs" || k == "parameters")
            {
                auto values = task::amplitudes(doc);
                std::vector<std::string> labels;
                std::vector<Json> channels;
                for (const auto &[name, vals] : values.items())
                {
                    for (size_t j = 0; j < vals.size(); ++j)
                    {
                        labels.push_back(name + " [" + std::to_string(j) + "]");
                        channels.push_back(Json::array({name, j}));
                    }
                }
                choose(r.title, labels,
                       [channels, k, append](int i)
                       {
                           append(k == "inputs" ? Json{{"parameters", Json::array({channels[i]})}, {"upper", .06}}
                                                : channels[i]);
                       });
            }
            else if (k == "index_dof")
            {
                choose(r.title, {"X", "Y", "Z", "Rx", "Ry", "Rz"}, [append](int i) { append(i); });
            }
            else
            {
                prompt(r.title, "0", [append](std::string s) { append(Json::parse(s)); });
            }
        }
        else
        {
            auto keys = kind == "instance"
                            ? std::vector<std::string>{"instance"}
                            : task::catalog().at("ordered").at(kind).at("keys").get<std::vector<std::string>>();
            std::vector<std::string> labels;
            for (const auto &key : keys)
            {
                labels.push_back(local(task::catalog().at(kind).at(key), "label", key) + "  [" + key + "]");
            }
            choose(
                r.title, labels,
                [this, kind, path, keys](int i)
                {
                    auto type = keys[i];
                    auto prefix = task::catalog().at(kind).at(type).value(
                        "prefix", kind == "cad_operation" ? type + "-" : kind + "_");
                    auto id = kind == "surface" ? std::string() : unique_name(task::names(doc, kind), prefix);
                    auto node = task::make_node(kind, kind == "instance" ? "" : type, id);
                    auto &params = node.at("params");
                    if (type == "cpgeo_cylinder")
                    {
                        params["fix_end_caps"] = task::surface_count(doc, doc.at(path.parent_pointer() / "name")) == 0;
                    }
                    for (auto &[key, v] : params.items())
                    {
                        std::string ref = key.starts_with("instance_name") ? "instance"
                                          : key.starts_with("rp_name")     ? "rp"
                                          : key == "part_name"             ? "part"
                                                                           : "";
                        if (!ref.empty())
                        {
                            auto list = task::names(doc, ref);
                            if (list.size() == 1)
                            {
                                v = list.front();
                            }
                        }
                    }
                    change(
                        [&]
                        {
                            auto &nodes = doc.at(path);
                            if (kind == "material" && params.at("part_name") != "")
                            {
                                task::assign_part(doc, params, params.at("part_name"));
                            }
                            if (kind == "instance")
                            {
                                auto first = std::ranges::find_if(nodes, [](const auto &n)
                                                                  { return n.at("kind") != "instance"; });
                                nodes.insert(first, node);
                            }
                            else
                            {
                                nodes.push_back(node);
                            }
                            if (kind == "surface")
                            {
                                task::remap_surfaces(doc, doc.at(path.parent_pointer()), -1, 0);
                            }
                            if (kind == "fea_component")
                            {
                                auto loads = task::amplitudes(doc);
                                if (loads.contains(id))
                                {
                                    for (auto &values : doc.at(task::module(doc, "steps") / "params" / "step_values"))
                                    {
                                        values[id] = loads.at(id);
                                    }
                                }
                            }
                            auto index = kind == "instance" ? size_t(std::ranges::find(nodes, node) - nodes.begin())
                                                            : nodes.size() - 1;
                            enter_child(path / index);
                        });
                });
        }
    }

    void Editor::enter_child(const Path &path)
    {
        rebuild();
        const auto row = std::ranges::find(rows, path, &Row::path);
        if (row != rows.end())
        {
            levels.back().cursor = int(row - rows.begin());
            levels.push_back({path, row->title});
        }
    }

    void Editor::add_response(const Path &root, const std::string &type)
    {
        const auto steps = task::names(doc, "step"), rps = task::names(doc, "rp");
        const auto rp = rps.empty() ? "" : rps.front(), step = steps.empty() ? "" : steps.front();
        const auto fn = root / "objective_function";
        const task::Objectives objectives(doc.at(root));
        change(
            [&]
            {
                Path item;
                std::string symbol;
                if (type == "source" || type == "file")
                {
                    int n = 0;
                    do
                    {
                        symbol = "v" + std::to_string(++n);
                        item = fn / "variables" / symbol;
                    } while (doc.contains(item));
                    doc[item] = {
                        {"type", "python"}, {"steps", steps}, {"loads", Json::array()}, {"function", "evaluate"}};
                    doc[item][type] = type == "file"
                                          ? ""
                                          : "def evaluate(states):\n    state = states[" + Json(step).dump() +
                                                "]\n    start, _ = state.apply().get_rgc_slice(" + Json(rp).dump() +
                                                ")\n    return state.gc_to_rgc(state.gc)[start + 1]";
                }
                else
                {
                    const auto table = root / (type == "metric" ? "metrics_terms" : "objective_terms");
                    item = table / doc[table].size();
                    Json response = {{"type", "displacement"},
                                     {"step_name", step},
                                     {"reference_point_name", rp},
                                     {"component", "uy"}};
                    if (type == "metric")
                    {
                        response["name"] = "";
                    }
                    else
                    {
                        symbol = "term_" + item.back();
                        if (type == "workspace")
                        {
                            response = {{"type", "workspace"},        {"reference_point_name", rp},
                                        {"kind", "workspace_plane"},  {"inputs", Json::array()},
                                        {"gauss_order", 2},           {"normalization", 1.0},
                                        {"case_names", Json::array()}};
                        }
                        else
                        {
                            response["direction"] = "minimize";
                            response["target"] = 0.0;
                        }
                        response["weight"] = 1.0;
                    }
                    doc[table].push_back(std::move(response));
                }
                if (!symbol.empty() && doc.contains(fn / "expression"))
                {
                    const auto &expr = objectives.expression;
                    doc[fn / "expression"] = expr.empty() ? symbol : expr + " + " + symbol;
                }
                enter_child(item);
            });
    }

    void Editor::expression(const Path &path)
    {
        const task::Objectives objectives(doc.at(path));
        const auto pos = path / "objective_function" / "expression";
        std::vector<std::string> labels = {tr("编辑表达式", "Edit expression"), tr("全部相加", "Sum all")};
        for (const auto &[name, _] : objectives.entries)
        {
            labels.push_back(name);
        }
        for (auto op : {"+", "-", "*", "/", "^", "(", ")", "abs(", "sqrt(", "exp(", "log(", "sin(", "cos(", "tan("})
        {
            labels.push_back(op);
        }
        choose(tr("目标表达式", "Expression"), labels,
               [this, labels, objectives, pos](int i)
               {
                   auto expr = i == 1 ? objectives.sum : objectives.expression;
                   if (i > 1)
                   {
                       expr += labels[i];
                   }
                   prompt(tr("目标表达式", "Expression"), expr,
                          [this, pos](std::string value) { change([&] { doc[pos] = value; }); });
                   replace = false;
               });
    }

    void Editor::assign(const Row &r, Json next)
    {
        const auto &path = r.path;
        const auto parent = path.parent_pointer();
        auto &p = doc.at(parent);
        const auto key = tail(path);
        if (doc.at(path) == next)
        {
            return;
        }
        change(
            [&]
            {
                if (path.empty())
                {
                    for (size_t i = 1; i < modules.size(); ++i)
                    {
                        task::module(next, modules[i]);
                    }
                    doc = next;
                    select(0);
                    return;
                }
                if (wizard())
                {
                    set_option(path, next);
                    return;
                }
                if (key == "label")
                {
                    doc["root"]["name"] = next;
                }
                if (key == "name" && p.contains("children"))
                {
                    auto family = p.at("kind").get<std::string>();
                    if (next == "" || contains(task::names(doc, family), next))
                    {
                        throw std::invalid_argument("Expected a unique name");
                    }
                    task::rename(doc, family, p.at(key), next);
                    if (family == "cad_operation")
                    {
                        p.at("params")["operation_id"] = next;
                    }
                    levels.back().title = next;
                }
                if (key == "part_name" && p.contains("material_model"))
                {
                    task::assign_part(doc, p, next);
                    return;
                }
                if (key == "material_model")
                {
                    auto updated = task::material(p.at("type"), next, p.contains("file"));
                    for (auto &[k, v] : updated.items())
                    {
                        if (k != key && p.contains(k) && p.at(k).is_array() == v.is_array())
                        {
                            v = p.at(k);
                        }
                    }
                    p = updated;
                    return;
                }
                if (key.starts_with("instance_name"))
                {
                    for (auto field : {"set_nodes_name", "element_name"})
                    {
                        if (p.contains(field))
                        {
                            p[field] = "";
                        }
                    }
                    auto set = "surface_name" + key.substr(13);
                    if (p.contains(set))
                    {
                        p[set] = "";
                    }
                }
                doc.at(path) = next;
                if (tail(parent.parent_pointer()) == "min_distance")
                {
                    doc.at(parent.parent_pointer() / key / parent.back()) = next;
                }
            });
    }

    void Editor::browse(const Row &row, const File &directory)
    {
        std::vector<File> dirs, files;
        for (const auto &entry : fs::directory_iterator(directory, fs::directory_options::skip_permission_denied))
        {
            std::error_code ec;
            if (entry.is_directory(ec))
            {
                dirs.push_back(entry.path());
            }
            else if (entry.is_regular_file(ec))
            {
                files.push_back(entry.path());
            }
        }
        std::sort(dirs.begin(), dirs.end());
        std::sort(files.begin(), files.end());
        std::vector<std::string> labels{"../"};
        for (const auto &dir : dirs)
        {
            labels.push_back(utf8(dir.filename()) + "/");
        }
        for (const auto &file : files)
        {
            labels.push_back(utf8(file.filename()));
        }
        choose(utf8(directory), std::move(labels),
               [this, row, directory, dirs = std::move(dirs), files = std::move(files)](size_t i)
               {
                   if (i == 0)
                   {
                       browse(row, directory.parent_path());
                   }
                   else if (i <= dirs.size())
                   {
                       browse(row, dirs[i - 1]);
                   }
                   else
                   {
                       assign(row, utf8(files[i - 1 - dirs.size()].lexically_proximate(base)));
                   }
               });
    }

    // Resolve the desktop snippet parameters before committing the source and its adjoint requests together.
    void Editor::snippet(const Path &path, const Json &spec, Json arguments)
    {
        const auto &parameters = spec.at("params");
        if (arguments.size() < parameters.size())
        {
            const auto &p = parameters.at(arguments.size());
            const std::string key = p.at("key"), source = p.at("source");
            auto next = [this, path, spec, arguments, key](Json val) mutable
            {
                arguments[key] = std::move(val);
                snippet(path, spec, std::move(arguments));
            };
            auto title = local(p, "label", key);
            std::vector<std::string> labels;
            if (source == "elements")
            {
                prompt(title, "C3D4", [next](std::string s) mutable { next(s); });
                return;
            }
            if (source.ends_with("axis") || source == "six_component")
            {
                int first = source == "rotation_axis" ? 3 : 0;
                labels = first ? std::vector<std::string>{"Rx", "Ry", "Rz"} : std::vector<std::string>{"X", "Y", "Z"};
                if (source == "six_component")
                {
                    labels.insert(labels.end(), {"Rx", "Ry", "Rz"});
                }
                choose(
                    title, labels, [next, first](int i) mutable { next(first + i); },
                    p.at("default").get<int>() - first);
                return;
            }
            if (source == "force_loads" || source == "moment_loads")
            {
                for (const auto &n : doc.at(task::module(doc, "loads") / "children"))
                {
                    if (n.at("params").at("type") ==
                        (source == "force_loads" ? "ConcentratedForce" : "ConcentratedMoment"))
                    {
                        labels.push_back(n.at("name"));
                    }
                }
            }
            else
            {
                labels = task::names(doc, source == "instances" ? "instance" : source == "load_steps" ? "step" : "rp");
            }
            choose(title, labels, [next, labels](int i) mutable { next(labels[i]); });
            return;
        }
        Json value = doc.at(path);
        std::string body = spec.at("body");
        auto put = [&](const std::string &token, const std::string &text)
        {
            size_t i = 0;
            while ((i = body.find(token, i)) != std::string::npos)
            {
                body.replace(i, token.size(), text);
                i += text.size();
            }
        };
        put("{states}", "states");
        for (const auto &[k, val] : arguments.items())
        {
            put("{" + k + (val.is_string() ? "!r}" : "}"), val.dump());
        }
        put("\n", "\n    ");
        value["steps"] = Json::array({arguments.at("step_name")});
        value["loads"] = Json::array();
        for (const auto *k : {"force_load_name", "moment_load_name"})
        {
            if (arguments.contains(k))
            {
                for (int i = 0; i < 3; ++i)
                {
                    value["loads"].push_back(Json::array({arguments.at(k), i}));
                }
            }
        }
        const auto source = "def " + value.value("function", "evaluate") + "(states):\n    " + body + "return " +
                            spec.at("result").get<std::string>();
        prompt(
            tr("替换函数及工况、雅可比列 · F2 确认", "Replace function, cases and Jacobian columns · F2 to confirm"),
            source,
            [this, path, value](const std::string &code) mutable
            {
                value["source"] = code;
                change([&] { doc.at(path) = value; });
            },
            true);
    }

    void Editor::edit(const Row &r, bool raw)
    {
        const auto &path = r.path;
        const auto &value = doc.at(path);
        const auto k = tail(path);
        const auto parent = path.parent_pointer();
        const auto &p = doc.at(parent);
        auto enter = [this, r, raw, value]()
        {
            const bool multi = raw || tail(r.path) == "source";
            prompt(
                r.title, raw ? value.dump(2) : show(value),
                [this, r, raw, value](std::string text)
                {
                    Json next = (!raw && value.is_string()) ? Json(text) : Json::parse(text);
                    if (!raw && value.is_number())
                    {
                        if (!next.is_number() || !std::isfinite(next.get<double>()) ||
                            (r.spec.value("type", "") == "int" && !next.is_number_integer()))
                        {
                            throw std::invalid_argument(tr("请输入有效数值", "Expected a valid number"));
                        }
                        if ((r.spec.contains("minimum") && next < r.spec.at("minimum")) ||
                            (r.spec.contains("maximum") && next > r.spec.at("maximum")))
                        {
                            throw std::invalid_argument(tr("数值超出范围", "Outside allowed range"));
                        }
                    }
                    assign(r, next);
                },
                multi);
        };
        if (raw)
        {
            enter();
            return;
        }
        Json list = r.spec.value("choices", Json::array());
        if (wizard() && tail(parent) == "workspace_channels")
        {
            const auto &inputs = doc.at(parent.parent_pointer()).at("pressures_kpa");
            for (const auto &[channel, _] : inputs.items())
            {
                list.push_back(std::stoi(channel));
            }
        }
        if (k == "component")
        {
            list = {"ux", "uy", "uz", "rx", "ry", "rz"};
        }
        if (k == "direction")
        {
            list = {"minimize", "maximize", "target"};
        }
        if (k == "kind" && !wizard())
        {
            list = {"workspace_plane", "workspace_space", "workspace_rotation", "workspace_pose"};
        }
        if (k == "step" || k == "step_name" || tail(parent) == "steps" ||
            tail(parent.parent_pointer()) == "task_step_list")
        {
            list = task::names(doc, "step");
        }
        if (k == "part_name")
        {
            list = task::names(doc, "part");
        }
        if (k == "material_name")
        {
            list = task::names(doc, "material");
        }
        if (k.starts_with("rp_name") || k == "reference_point" || k == "reference_point_name")
        {
            list = task::names(doc, "rp");
        }
        if (k.starts_with("instance_name"))
        {
            list = task::names(doc, "instance");
        }
        if (k == "obj_name")
        {
            list = task::names(doc, "rp");
            for (const auto &id : task::names(doc, "instance"))
            {
                list.push_back(id);
            }
        }
        if (k == "input_id" || k == "tool_id" || k == "object_id")
        {
            list = task::names(doc, "cad_operation");
        }
        if (k == "surface_index" || k == "related_surface_index" || k == "surf_idx")
        {
            for (const auto &level : levels)
            {
                const auto &node = doc.at(level.path);
                if (node.contains("part_name"))
                {
                    for (int i = 0; i < task::surface_count(doc, node.at("part_name")); ++i)
                    {
                        list.push_back(i);
                    }
                }
            }
        }
        if (k.starts_with("surface_name") || k == "set_nodes_name" || k == "elementname" || k == "element_name" ||
            k == "exterior_surface")
        {
            bool element = k.starts_with("element"), nodes = k == "set_nodes_name";
            list = Json::array();
            if (k == "elementname")
            {
                list.push_back("");
            }
            auto instance = p.value("instance_name" + (k.starts_with("surface_name") ? k.substr(12) : ""), "");
            for (const auto &part : doc.at(task::module(doc, "geometry") / "children"))
            {
                if (k == "exterior_surface" ? part.at("params") != p
                    : p.contains("part_name")
                        ? part.at("name") != p.at("part_name")
                        : !instance.empty() && !std::ranges::any_of(part.at("children"), [&](const auto &n)
                                                                    { return n.at("name") == instance; }))
                {
                    continue;
                }
                auto type = part.at("params").at("type");
                if (element)
                {
                    list.push_back(type == "BoxPart" ? "C3D8" : "C3D4");
                    if (type == "OffsetBoundaryPart")
                    {
                        list.push_back("C3D6");
                    }
                }
                else if (type == "BoxPart" || type == "CADPart")
                {
                    list.push_back(nodes ? "all" : "extern");
                    if (type == "BoxPart")
                    {
                        for (auto side : {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"})
                        {
                            list.push_back(std::string(nodes ? "nodes_" : "surface_") + side);
                        }
                    }
                    else
                    {
                        list.push_back(nodes ? "surface_all" : "part_extern");
                    }
                }
                else
                {
                    int i = 0;
                    for (const auto &item : part.at("children"))
                    {
                        if (item.at("kind") == "surface")
                        {
                            const auto &settings = item.at("params");
                            auto prefix = std::format("surface_{}_", i++);
                            list.push_back(prefix + "All");
                            if (nodes &&
                                (settings.at("type") == "bsp_cylinder" || settings.value("fix_end_caps", false)))
                            {
                                list.push_back(prefix + "Head");
                                list.push_back(prefix + "Bottom");
                            }
                            if (type == "OffsetBoundaryPart" && i > 1)
                            {
                                list.push_back(prefix + "offset");
                            }
                        }
                    }
                }
            }
        }
        if (list.empty())
        {
            enter();
            return;
        }
        std::vector<std::string> labels;
        int current = 0;
        for (auto &item : list)
        {
            if (item == value)
            {
                current = int(labels.size());
            }
            labels.push_back(item == "" ? tr("全部", "All") : show(item));
        }
        if (!r.spec.contains("choices") || k == "elementname")
        {
            labels.push_back(tr("手动输入…", "Custom…"));
        }
        choose(
            r.title, labels,
            [this, r, list, enter](int i)
            {
                if (i == int(list.size()))
                {
                    enter();
                }
                else
                {
                    assign(r, list[i]);
                }
            },
            current);
    }

    void Editor::rearrange(const Row &r, int offset)
    {
        if (!r.removable)
        {
            return;
        }
        auto parent = r.path.parent_pointer();
        auto &items = doc.at(parent);
        if (items.is_object())
        {
            if (offset)
            {
                std::vector<std::string> keys;
                for (const auto &[name, _] : items.items())
                {
                    keys.push_back(name);
                }
                int from = int(std::ranges::find(keys, r.path.back()) - keys.begin());
                int to = from + offset;
                if (to < 0 || to >= int(keys.size()))
                {
                    return;
                }
                std::swap(keys[from], keys[to]);
                change(
                    [&]
                    {
                        auto next = Json::object();
                        for (const auto &name : keys)
                        {
                            next[name] = std::move(items.at(name));
                        }
                        items = std::move(next);
                        levels.back().cursor += offset;
                    });
                return;
            }
            if (tail(parent.parent_pointer()) == "step_values")
            {
                change([&] { items.erase(r.path.back()); });
            }
            else
            {
                change([&]
                       { task::rename(doc, parent.back() == "variables" ? "variable" : "step", r.path.back(), ""); });
            }
            return;
        }
        int from = std::stoi(r.path.back()), to = from + offset;
        if (to < 0 || to >= int(items.size()))
        {
            return;
        }
        const auto node = items.at(from);
        const std::string family = node.is_object() && node.contains("children") ? node.value("kind", "") : "";
        if (offset && !family.empty() && items.at(to).at("kind") != family)
        {
            return;
        }
        change(
            [&]
            {
                if (offset)
                {
                    std::swap(items.at(from), items.at(to));
                    levels.back().cursor += offset;
                }
                else
                {
                    if (!family.empty() && family != "surface")
                    {
                        if (family == "part")
                        {
                            for (const auto &child : node.at("children"))
                            {
                                if (child.at("kind") == "instance")
                                {
                                    task::rename(doc, "instance", child.at("name"), "");
                                }
                            }
                        }
                        if (family == "part" || family == "material")
                        {
                            auto &up = doc.at(task::module(doc, "updater") / "params" /
                                              (family == "part" ? "geometry" : "materials"));
                            up.erase(std::remove_if(up.begin(), up.end(), [&](const auto &u)
                                                    { return u.at(family + "_name") == node.at("name"); }),
                                     up.end());
                        }
                        task::rename(doc, family, node.at("name"), "");
                    }
                    items.erase(items.begin() + from);
                }
                if (parent.back() == "objective_terms")
                {
                    task::reorder_terms(doc.at(parent.parent_pointer()), from, offset ? to : -1);
                }
                if (family == "surface")
                {
                    int first = 0;
                    while (first < int(items.size()) && items.at(first).at("kind") == "instance")
                    {
                        ++first;
                    }
                    task::remap_surfaces(doc, doc.at(parent.parent_pointer()), from - first, offset ? to - first : -1);
                }
            });
    }
    void Editor::write(SaveMode mode)
    {
        const bool overview = mode == SaveMode::overview;
        if (overview && !source.empty() && doc == baseline)
        {
            closed = showOverview = true;
            return;
        }
        auto commit = [this, overview](const File &file)
        {
            auto next = task::save(doc, base, file);
            if (base != file.parent_path())
            {
                undo.clear();
                redo.clear();
            }
            base = file.parent_path();
            saved = source = file;
            baseline = doc = std::move(next);
            rebuild();
            message = tr("已保存 ", "Saved ") + utf8(file);
            closed = showOverview = overview;
        };
        if (mode != SaveMode::copy && !source.empty())
        {
            if (overview)
            {
                choose(tr("保存修改并进入总览？", "Save changes and open overview?"),
                       {tr("保存并进入总览", "Save and open overview"), tr("继续编辑", "Keep editing")},
                       [this, commit](int i)
                       {
                           if (i == 0)
                           {
                               commit(source);
                           }
                       });
            }
            else
            {
                commit(source);
            }
            return;
        }
        prompt(overview ? tr("保存并进入总览", "Save and open overview") : tr("另存为", "Save as"),
               utf8((archive.empty() ? base : fs::current_path()) / (doc.value("label", "untitled") + ".morph")),
               [this, commit](std::string text)
               {
                   if (text.empty())
                   {
                       throw std::invalid_argument("Empty file name");
                   }
                   auto file = fs::absolute(fs::path(text)).lexically_normal();
                   if (file.extension() != ".morph")
                   {
                       file += ".morph";
                   }
                   if (!archive.empty() && fs::exists(file) && fs::equivalent(file, archive))
                   {
                       throw std::invalid_argument(
                           tr("请另存为新任务", "Save the archived definition under another name"));
                   }
                   if (fs::exists(file))
                   {
                       choose(tr("覆盖已有文件？", "Replace existing file?"), {tr("取消", "Cancel"), utf8(file)},
                              [commit, file](int i)
                              {
                                  if (i)
                                  {
                                      commit(file);
                                  }
                              });
                   }
                   else
                   {
                       commit(file);
                   }
               });
    }

    void Editor::input(const Event &event)
    {
        error.clear();
        message.clear();
        try
        {
            dispatch(event);
        }
        catch (const std::exception &ex)
        {
            error = ex.what();
        }
    }

    void Editor::dispatch(const Event &e)
    {
        if (inputBox)
        {
            if (e == Event::Escape)
            {
                inputBox.reset();
                accept = {};
                closed = toolbox;
                return;
            }
            if ((e == Event::Return && !multiline) || e == Event::F2 || e == Event::CtrlS)
            {
                auto callback = std::move(accept);
                auto editor = std::move(inputBox);
                try
                {
                    callback(buffer);
                }
                catch (...)
                {
                    inputBox = std::move(editor);
                    accept = std::move(callback);
                    throw;
                }
                return;
            }
            if (replace && e.is_character())
            {
                buffer.clear();
                caret = 0;
            }
            replace = false;
            inputBox->OnEvent(e);
            return;
        }
        auto key = e.is_character() ? e.character() : "";
        if (key.size() == 1 && key[0] >= 'A' && key[0] <= 'Z')
        {
            key[0] += 32;
        }
        auto move = [&](int &index, int count)
        {
            if (e == Event::Home)
            {
                index = 0;
            }
            else if (e == Event::End)
            {
                index = count - 1;
            }
            else
            {
                index += e == Event::ArrowUp || key == "k"     ? -1
                         : e == Event::ArrowDown || key == "j" ? 1
                         : e == Event::PageUp                  ? -10
                         : e == Event::PageDown                ? 10
                                                               : 0;
            }
            index = std::clamp(index, 0, std::max(0, count - 1));
        };
        if (pick)
        {
            if (e == Event::Escape || key == "q" || (e == Event::ArrowLeft && !choosing && !toolbox))
            {
                pick = {};
                closed = choosing || toolbox;
            }
            else if (e == Event::Return)
            {
                auto action = std::move(pick);
                pick = {};
                action(choice);
            }
            else
            {
                move(choice, int(choices.size()));
            }
            return;
        }
        if (toolbox || choosing)
        {
            closed = true;
            return;
        }
        if (e == Event::Escape || e == Event::Backspace || e == Event::ArrowLeft || key == "q")
        {
            if (key != "q" && levels.size() > 1)
            {
                levels.pop_back();
                rebuild();
            }
            else if (e == Event::ArrowLeft)
            {
                sidebar = !wizard();
            }
            else if (doc == baseline)
            {
                closed = true;
            }
            else
            {
                choose(tr("放弃未保存的更改？", "Discard unsaved changes?"),
                       {tr("继续编辑", "Continue editing"), tr("放弃更改", "Discard")},
                       [this](int i) { closed = i == 1; });
            }
        }
        else if (wizard() && (e == Event::Tab || e == Event::TabReverse || key == "a" || key == "m" ||
                              (key.size() == 1 && key[0] >= '1' && key[0] <= '8')))
        {
            message = tr("按 S 生成任务后进入模块编辑", "Press S to generate the task and open its modules");
        }
        else if (key.size() == 1 && key[0] >= '1' && key[0] <= '8')
        {
            select(key[0] - '1');
        }
        else if (e == Event::Tab || e == Event::TabReverse)
        {
            select((section + (e == Event::Tab ? 1 : 7)) % 8);
        }
        else if (key == "s" || e == Event::F2 || e == Event::CtrlS)
        {
            if (wizard())
            {
                generate();
            }
            else
            {
                write(SaveMode::current);
            }
        }
        else if (key == "a")
        {
            write(SaveMode::copy);
        }
        else if (key == "m")
        {
            write(SaveMode::overview);
        }
        else if (key == "u" || key == "y")
        {
            restore(key == "y");
        }
        else if (key == "?")
        {
            choose(tr("编辑快捷键", "Editing shortcuts"),
                   {tr("1–8 / Tab   切换模块", "1–8 / Tab    Change module"),
                    tr("←    上一级或左栏    →    进入右栏", "←    Parent or module list    →    Enter form"),
                    tr("↑ ↓    选择条目    Enter    打开或编辑", "↑ ↓    Select    Enter    Open / edit"),
                    tr("+   添加    -   删除    [ ]   上移 / 下移", "+    Add    -    Delete    [ ]    Reorder"),
                    tr("F3   浏览文件    F4   编辑当前条目的 JSON", "F3    Browse files    F4    Edit row as JSON"),
                    tr("U / Y   撤销 / 重做", "U / Y    Undo / redo"),
                    tr("S   保存    A   另存为    自动复制外部资产",
                       "S    Save    A    Save as    Both include external assets"),
                    tr("F2   接受多行编辑    Esc   取消或返回", "F2    Accept multiline edits    Esc    Cancel / back"),
                    tr("M   进入总览，C 检查，R 运行", "M    Open overview, then C to check or R to run"),
                    tr("Q   返回监视页", "Q    Back to monitor")},
                   [](int) {});
        }
        else if (sidebar)
        {
            if (e == Event::ArrowRight || e == Event::Return)
            {
                sidebar = false;
                return;
            }
            int next = section;
            move(next, int(modules.size()));
            if (next != section)
            {
                select(next, true);
            }
        }
        else if (!rows.empty())
        {
            int &cursor = levels.back().cursor;
            const auto row = rows[cursor];
            if (e == Event::Return || e == Event::ArrowRight)
            {
                activate(row);
            }
            else if (e == Event::F3 && row.action.empty())
            {
                const auto key = tail(row.path);
                if (key == "file" || key == "mesh_file" || key == "path_stl")
                {
                    const auto dir = (base / doc.at(row.path).get<File>()).parent_path();
                    browse(row, doc.at(row.path) != "" && fs::is_directory(dir) ? dir : base);
                }
                else
                {
                    message = tr("请选择文件路径参数", "Select a file field");
                }
            }
            else if (e == Event::F4 && row.action.empty())
            {
                edit(row, true);
            }
            else if (key == "+")
            {
                std::vector<Row> items;
                std::vector<std::string> labels;
                for (auto &item : rows)
                {
                    if (item.inserts)
                    {
                        items.push_back(item);
                        labels.push_back(item.title);
                    }
                }
                if (items.empty())
                {
                    message = tr("当前表单没有可添加的条目", "No items to add in this form");
                }
                else if (items.size() == 1)
                {
                    run_action(items[0]);
                }
                else
                {
                    choose(tr("添加", "Add"), labels, [this, items](int i) { run_action(items[i]); });
                }
            }
            else if (key == "[" || key == "]")
            {
                rearrange(row, key == "[" ? -1 : 1);
            }
            else if ((e == Event::Delete || key == "-") && row.removable)
            {
                choose(tr("删除条目并更新关联引用？", "Remove item and update references?"),
                       {tr("取消", "Cancel"), tr("删除 ", "Remove ") + row.title},
                       [this, row](int i)
                       {
                           if (i)
                           {
                               rearrange(row, 0);
                           }
                       });
            }
            else
            {
                move(cursor, int(rows.size()));
            }
        }
    }
    Element Editor::render(int width, int height) const
    {
        auto title = hbox(
            {label("  MorphOpt   ", teal) | bold,
             label(toolbox ? tr("结果工具", "Result tools") : tr("任务编辑器", "Task editor"), blue) | bold,
             label(doc.is_null() ? "" : "   " + doc.value("label", "") + (doc != baseline ? "  ●" : ""), amber) | flex,
             label(source.empty() ? "" : utf8(source.filename()) + "  ", muted)});
        Elements content;
        if (!levels.empty() && !toolbox)
        {
            Elements nav;
            if (wizard())
            {
                nav.push_back(label(tr("  S  生成任务", "  S  Generate task"), teal) | bold);
            }
            for (int i = 0; !wizard() && i < int(modules.size()); ++i)
            {
                auto name = label((sidebar && section == i ? "› " : "  ") + std::to_string(i + 1) + "  " + heading(i),
                                  section == i ? teal : white);
                if (section == i)
                {
                    name = name | bold;
                    if (sidebar)
                    {
                        name = name | bgcolor(selection);
                    }
                }
                nav.push_back(name);
            }
            nav.push_back(filler());
            nav.push_back(label(tr("  操作历史", "  Revisions"), muted));
            nav.push_back(label(std::format("  U  {}   Y  {}", undo.size(), redo.size()), blue));
            std::string crumb;
            for (const auto &l : levels)
            {
                crumb += (crumb.empty() ? "" : "  /  ") + l.title;
            }
            Elements lines;
            int cursor = levels.back().cursor;
            for (int i = 0; i < int(rows.size()); ++i)
            {
                const auto &r = rows[i];
                auto prefix = label(!sidebar && i == cursor ? " › " : "   ", teal);
                if (!r.action.empty() && r.value.empty())
                {
                    lines.push_back(hbox({prefix, label(r.title, teal), filler(), label("  ↵  ", muted)}));
                }
                else
                {
                    const auto &v = doc.at(r.path);
                    lines.push_back(
                        hbox({prefix, label(r.title, white) | size(WIDTH, EQUAL, std::clamp((width - 32) / 2, 15, 32)),
                              label("  " + (r.value.empty() ? "—" : r.value), v.is_structured() ? blue : amber) | flex,
                              label(v.is_structured() ? "  › " : "    ", muted)}));
                }
            }
            auto details = rows.empty() ? "" : rows[cursor].help;
            if (!rows.empty() && rows[cursor].action == "expression")
            {
                details = rows[cursor].value;
            }
            else if (!rows.empty() && rows[cursor].action.empty())
            {
                auto key = rows[cursor].path.back();
                details = key + "    " + details;
                if (key == "file" || key == "mesh_file" || key == "path_stl")
                {
                    details += tr("F3 浏览文件", "F3 Browse files");
                }
                if (!rows[cursor].value.empty())
                {
                    details += "   " + rows[cursor].value;
                }
            }
            if (sidebar)
            {
                details = tr("↑↓ 选择模块 · → 或 Enter 进入表单", "↑↓ Select module · → or Enter to edit");
            }
            auto form = vbox({scrolling(std::move(lines), cursor, !sidebar), separator() | color(line),
                              wrapped(details, width - 34, muted) | size(HEIGHT, LESS_THAN, 3)});
            content.push_back(hbox({panel(tr("模型", "Model"), vbox(std::move(nav))) | size(WIDTH, EQUAL, 26),
                                    panel(crumb, form) | flex}) |
                              flex);
        }
        else
        {
            content.push_back(filler());
        }
        Element main = vbox(std::move(content)) | flex;
        if (inputBox || pick)
        {
            Element dialog;
            if (inputBox)
            {
                auto input = inputBox->Render() | color(replace ? teal : white) | bgcolor(background) | flex;
                dialog = panel(
                    caption,
                    vbox({input | size(HEIGHT, EQUAL, multiline ? height - 12 : 1), separator() | color(line),
                          hbox({shortcut(multiline ? "F2" : "Enter", tr("确认", "Accept")),
                                shortcut("Esc", tr("取消", "Cancel")),
                                label(replace ? tr("  键入替换，方向键修改", " Type to replace, arrows to edit") : "",
                                      muted)})}));
            }
            else
            {
                Elements lines;
                for (int i = 0; i < int(choices.size()); ++i)
                {
                    lines.push_back(label((i == choice ? " › " : "   ") + choices[i], i == choice ? teal : white));
                }
                dialog = panel(
                    caption, vbox({scrolling(std::move(lines), choice) |
                                       size(HEIGHT, EQUAL, std::min(height - 12, int(choices.size()))),
                                   separator() | color(line),
                                   hbox({shortcut("↑↓", tr("选择", "Select")), shortcut("Enter", tr("确定", "Confirm")),
                                         shortcut("Esc", tr("返回", "Back"))})}));
            }
            main = dbox({main, dialog | clear_under |
                                   size(WIDTH, EQUAL, multiline && inputBox ? width - 6 : std::min(width - 8, 86)) |
                                   center});
        }
        return vbox({title, separator() | color(line), main,
                     label("  " + (error.empty() ? message : error), error.empty() ? teal : red),
                     hbox({wizard() ? shortcut("S", tr("生成任务", "Generate")) : shortcut("1–8", tr("模块", "Module")),
                           sidebar ? shortcut("↑↓", tr("选择", "Select")) : shortcut("↵", tr("编辑", "Edit")),
                           sidebar ? shortcut("→", tr("进入", "Enter")) : shortcut("+/-", tr("增删", "Add/del")),
                           sidebar ? text("") : shortcut("←", tr("上一级", "Parent")),
                           width >= 105 ? shortcut("U/Y", tr("撤销/重做", "Undo/redo")) : text(""),
                           wizard() ? text("") : shortcut("M", tr("总览", "Overview")),
                           wizard() ? text("") : shortcut("S", tr("保存", "Save")),
                           wizard() ? text("") : shortcut("A", tr("另存", "As")), shortcut("?", tr("帮助", "Help")),
                           shortcut("Q", tr("返回", "Back"))}) |
                         bgcolor(surface)}) |
               bgcolor(background) | color(white);
    }
}
