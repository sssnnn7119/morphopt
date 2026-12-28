#include "monitor.h"

#include <format>
#include <initializer_list>

namespace morphopt::tui
{
    namespace
    {
        using Rows = std::vector<TaskSection::Row>;

        std::string value_text(const Json &value)
        {
            if (value.is_string())
            {
                return value.get_ref<const std::string &>();
            }
            if (value.is_number_float())
            {
                return std::format("{}", value.get<double>());
            }
            if (value.is_structured())
            {
                std::string list;
                for (const auto &[key, item] : value.items())
                {
                    if (!list.empty())
                    {
                        list += value.is_object() ? "  " : ", ";
                    }
                    if (value.is_object())
                    {
                        list += key + "=";
                    }
                    list += value_text(item);
                }
                return value.is_object() ? list : "[" + list + "]";
            }
            return value.dump();
        }

        /// Expand nested declarations, keeping coordinate vectors and matrix rows together.
        void fields(Rows &rows, const Json &data, int depth, bool typed = false)
        {
            for (const auto &[key, value] : data.items())
            {
                if (key == "params" && value.is_object())
                {
                    fields(rows, value, depth);
                    continue;
                }
                if (key == "generated_by" || (typed && (key == "type" || key == "operation_type")))
                {
                    continue;
                }
                const auto name = data.is_array() ? "[" + key + "]" : key;
                if (value.is_object() ||
                    (value.is_array() && !value.empty() && (value.front().is_structured() || value.size() > 12)))
                {
                    if (!value.empty())
                    {
                        const auto type = value.contains("type") && value.at("type").is_string()
                                              ? value.at("type").get<std::string>()
                                              : "";
                        rows.push_back({name, type, depth, true});
                        fields(rows, value, depth + 1, !type.empty());
                    }
                }
                else if (value.is_string() && (key == "source" || key == "data"))
                {
                    // Never dump inline scripts or encoded STEP assets into the terminal.
                    rows.push_back({name, std::format("{} bytes", value.get_ref<const std::string &>().size()), depth});
                }
                else
                {
                    rows.push_back({name, value_text(value), depth});
                }
            }
        }

        std::string highlights(const Json &params, std::initializer_list<const char *> keys)
        {
            std::string result;
            for (const auto key : keys)
            {
                if (params.contains(key) && params.at(key) != "")
                {
                    result += std::format("  {}={}", key, value_text(params.at(key)));
                }
            }
            return result;
        }

        /// Surface numbering restarts for each part and excludes instances and CAD operations.
        void components(const Json &node, Rows &details, Rows &summary, int depth)
        {
            const auto &settings = node.at("params");
            if (node.at("kind") == "objective")
            {
                const model::Objectives objectives(settings);
                details.push_back({"expression", objectives.expression});
                summary.push_back(details.back());
                for (const auto &[name, path] : objectives.entries)
                {
                    const auto &term = settings.at(path);
                    const auto type = term.value("type", "");
                    details.push_back({name, type, 0, true});
                    fields(details, term, 1, true);
                    summary.push_back(
                        {name,
                         type + highlights(term, {"step", "step_name", "reference_point", "reference_point_name",
                                                  "component", "direction", "weight", "gauss_order", "function"}),
                         1});
                }
                if (settings.contains("metrics_terms"))
                {
                    for (const auto &[i, term] : settings.at("metrics_terms").items())
                    {
                        const auto name = term.value("name", "");
                        details.push_back({"metric " + (name.empty() ? i : name), term.value("type", ""), 0, true});
                        fields(details, term, 1, true);
                    }
                }
                return;
            }
            fields(details, settings, depth, depth > 0);
            if (!node.contains("children"))
            {
                return;
            }
            int surface = 0;
            for (const auto &child : node.at("children"))
            {
                const auto &params = child.at("params");
                const auto kind = child.at("kind").get<std::string>();
                const auto name = kind == "surface" ? std::format("surface_{}", surface++) : child.value("name", kind);
                const auto type = params.value("type", params.value("operation_type", kind));
                details.push_back({name, type, depth, true});
                if (kind == "part")
                {
                    summary.push_back({name, type + highlights(params, {"fea_seed_size", "mesh_size", "mesh_order"})});
                }
                else if (kind == "surface")
                {
                    summary.push_back({name, type + highlights(params, {"r0", "length", "fix_end_caps"}), 1});
                }
                else if (kind == "material")
                {
                    summary.push_back({name, params.value("material_model", type) +
                                                 highlights(params, {"part_name", "elementname"})});
                }
                components(child, details, summary, depth + 1);
            }
        }

        void summarize(const std::string &kind, const Json &params, Rows &summary)
        {
            if (kind == "steps" && params.contains("step_values"))
            {
                const auto &cases = params.at("step_values");
                if (cases.size() > 4)
                {
                    summary.push_back({"step_values", std::to_string(cases.size())});
                    return;
                }
                for (const auto &[name, loads] : cases.items())
                {
                    summary.push_back({name, value_text(loads)});
                }
            }
            else if (kind == "updater")
            {
                for (const auto key : {"geometry", "materials"})
                {
                    if (!params.contains(key))
                    {
                        continue;
                    }
                    for (const auto &item : params.at(key))
                    {
                        const auto name = item.value("part_name", item.value("material_name", key));
                        const auto strategy =
                            item.contains("update_strategy") ? item.at("update_strategy").value("type", "") : "";
                        summary.push_back({name, strategy + highlights(item, {"max_step_iter", "max_step_length"})});
                        if (item.contains("constraints"))
                        {
                            for (const auto &constraint : item.at("constraints"))
                            {
                                summary.push_back({constraint.value("type", ""),
                                                   value_text(constraint.value("params", Json::object())), 1});
                            }
                        }
                    }
                }
            }
        }
    }

    std::vector<TaskSection> describe_task(const Json &document)
    {
        const auto &root = document.at("root");
        std::vector<TaskSection> sections{{"summary", {}}};
        Rows summary;
        summary.push_back({"label", document.value("label", root.value("name", ""))});
        summary.push_back({"result_folder", document.value("result_folder", "")});
        fields(summary, root.at("params"), 0);
        for (const auto &module : root.at("children"))
        {
            const auto kind = module.at("kind").get<std::string>();
            auto &section = sections.emplace_back(TaskSection{kind, {}});
            const auto before = summary.size();
            components(module, section.rows, summary, 0);
            summarize(kind, module.at("params"), summary);
            if (summary.size() != before)
            {
                summary.insert(summary.begin() + before, {kind, {}, 0, true});
            }
        }
        sections.front().rows = std::move(summary);
        return sections;
    }
}
