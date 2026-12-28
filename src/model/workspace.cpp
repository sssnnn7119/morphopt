#include "validation.h"
#include "utils/workspace_samples.h"
#include <algorithm>
#include <format>
#include <set>

namespace morphopt::model
{
    std::string workspace_limit_issue(const Json &value, bool zh)
    {
        if (!valid_number(value) || value <= 0)
        {
            return zh ? "载荷上限须为有限正数。" : "Load limits must be positive finite numbers.";
        }
        return {};
    }

    bool valid_channel(const Json &channels, const Json &pair)
    {
        if (!pair.is_array() || pair.size() != 2 || !pair[0].is_string() || !pair[1].is_number_integer())
        {
            return false;
        }
        const auto &name = pair[0].get_ref<const std::string &>();
        return channels.contains(name) && pair[1] >= 0 && pair[1] < channels.at(name).size();
    }

    static std::string input_issue(const Json &term, const Json &channels, bool zh)
    {
        const auto kind = term.value("kind", "workspace_plane");
        if (kind != "workspace_plane" && kind != "workspace_space" && kind != "workspace_pose" &&
            kind != "workspace_rotation")
        {
            return zh ? "请选择有效的工作空间类型。" : "Select a valid workspace type.";
        }
        if (term.contains("gauss_order") &&
            (!term.at("gauss_order").is_number_integer() || term.at("gauss_order") < 1 || term.at("gauss_order") > 64))
        {
            return zh ? "高斯阶数须为 1 至 64 的整数。" : "Gauss order must be an integer from 1 to 64.";
        }
        const auto inputs = term.value("inputs", Json::array());
        const size_t dimension = kind == "workspace_plane" ? 2 : 3;
        if (inputs.size() != dimension)
        {
            return zh ? std::format("当前已选择 {} 个独立输入，该工作空间需要 {} 个。请勾选对应的载荷参数。",
                                    inputs.size(), dimension)
                      : std::format("{} independent inputs selected. This workspace requires {}. Select the "
                                    "corresponding load parameters.",
                                    inputs.size(), dimension);
        }
        std::set<Json> seen;
        for (const auto &input : inputs)
        {
            if (auto error = workspace_limit_issue(field(input, "upper"), zh); !error.empty())
            {
                return error;
            }
            if (!input.contains("parameters") || input.at("parameters").empty())
            {
                return zh ? "每个工作空间输入至少包含一个载荷参数。"
                          : "Each workspace input needs at least one load parameter.";
            }
            for (const auto &pair : input.at("parameters"))
            {
                if (!valid_channel(channels, pair) || !seen.insert(pair).second)
                {
                    return zh ? "载荷参数须存在，且只能属于一个独立输入。"
                              : "Load parameters must exist and belong to only one independent input.";
                }
            }
        }
        return {};
    }

    std::string workspace_issue(const Json &doc, const Json &term, bool zh)
    {
        const auto points = names(doc, "rp");
        if (std::ranges::find(points, term.value("reference_point_name", "")) == points.end())
        {
            return zh ? "请选择工作空间对应的参考点。" : "Select the reference point for this workspace.";
        }
        if (auto error = input_issue(term, amplitudes(doc), zh); !error.empty())
        {
            return error;
        }
        const auto ids = term.value("case_names", Json::array());
        if (ids.empty())
        {
            return zh ? "当前未关联工作空间工况。修改载荷输入、上限或高斯阶数可生成工况。"
                      : "No workspace cases linked. Change the load inputs, limits or Gauss order to generate cases.";
        }
        const size_t order = term.value("gauss_order", 2);
        if (ids.size() != (term.value("kind", "workspace_plane") == "workspace_plane" ? 4 * order : 6 * order * order))
        {
            return zh ? std::format("工作空间工况数与高斯阶数 {} 不符。请调整阶数以重新生成工况。", order)
                      : std::format(
                            "Workspace case count does not match Gauss order {}. Change the order to regenerate cases.",
                            order);
        }
        const auto &cases = doc.at(module(doc, "steps") / "params" / "step_values");
        for (const auto &id : ids)
        {
            if (!id.is_string() || !cases.contains(id.get_ref<const std::string &>()))
            {
                return (zh ? "缺少工作空间工况 · " : "Missing workspace case · ") +
                       (id.is_string() ? id.get<std::string>() : id.dump());
            }
        }
        return {};
    }

    static std::string sample_workspace(Json &doc, const Path &path)
    {
        auto &term = doc.at(path);
        const auto base = amplitudes(doc);
        if (auto error = input_issue(term, base, false); !error.empty())
        {
            return error;
        }
        const auto inputs = term.at("inputs");
        const int dimension = int(inputs.size());
        const int order = term.value("gauss_order", 2);
        const auto retained = case_references(doc, path).retained;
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
        // A retained sample becomes an independent case with its original amplitudes.
        for (auto it = owners.begin(); it != owners.end();)
        {
            if (it.value() == owner)
            {
                if (!retained.contains(it.key()))
                {
                    cases.erase(it.key());
                }
                it = owners.erase(it);
            }
            else
            {
                ++it;
            }
        }
        const auto prefix = term.value("name", "workspace_" + std::to_string(std::stoi(path.back()) + 1));
        auto ids = Json::array();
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
                                      const auto stem = prefix + "_case_" + std::to_string(ids.size() + 1);
                                      auto name = stem;
                                      for (int i = 2; cases.contains(name); ++i)
                                      {
                                          name = stem + "_" + std::to_string(i);
                                      }
                                      cases[name] = std::move(loads);
                                      owners[name] = owner;
                                      ids.push_back(name);
                                  });
        term["case_names"] = std::move(ids);
        term.erase("case_signature");
        return {};
    }

    void workspace_cases(Json &doc, const Path &path)
    {
        if (auto error = sample_workspace(doc, path); !error.empty())
        {
            throw std::runtime_error(error);
        }
    }

    void edit_workspace(Json &doc, const Path &path, const std::string &key, Json value)
    {
        auto &term = doc.at(path);
        const auto &old = field(term, key);
        if (value == old)
        {
            return;
        }
        const bool first_point = key == "reference_point_name" && text(term, key).empty();
        const bool dimensions = key == "kind" && ((old == "workspace_plane") != (value == "workspace_plane"));
        const bool sampling = key == "inputs" || key == "gauss_order" || dimensions;
        term[key] = std::move(value);
        const bool sampled =
            !field(term, "case_names").empty() || term.contains("id") || term.contains("case_signature");
        if (!sampling && (sampled || !first_point))
        {
            return;
        }
        if (!sampled)
        {
            const auto points = names(doc, "ReferencePoint");
            if (std::ranges::find(points, text(term, "reference_point_name")) == points.end())
            {
                return;
            }
        }
        // Incomplete selections stay editable. The model's issue list reports missing inputs.
        sample_workspace(doc, path);
    }
}
