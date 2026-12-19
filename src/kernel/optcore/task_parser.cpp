#include "optcore/task_parser.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <set>

namespace morphopt
{
    using detail::require;

    TaskParser::TaskParser(const std::filesystem::path &p_path)
        : m_directory(std::filesystem::absolute(p_path).parent_path())
    {
        std::ifstream stream(p_path);
        if (!stream)
        {
            throw std::runtime_error("Cannot open task: " + p_path.string());
        }
        m_document = Json::parse(stream);
    }

    Controller TaskParser::parse(std::optional<ObjectiveFunction> p_objective) const
    {
        const bool compiled = p_objective.has_value();
        auto document = m_document;
        auto &root = document.at("root");
        require(text(root, "kind") == "problem", "Expected problem root");
        const std::set<std::string> kinds{"geometry", "loads", "steps", "materials", "solver", "updater", "objective"};
        auto nodes = Json::object();
        History history;
        for (auto &node : root.at("children"))
        {
            const auto kind = text(node, "kind");
            require(kinds.contains(kind) && !nodes.contains(kind), "Unknown or duplicate component: " + kind);
            auto &runtime = nodes[kind];
            runtime = node;
            if (kind == "geometry" || (!compiled && kind == "objective"))
            {
                prepare_assets(runtime, node, history);
            }
        }
        auto params = parse_params(nodes);
        Solver solver(nodes.at("solver").at("params").value("task_step_list", std::vector<std::vector<std::string>>{}));
        auto updater = parse_updaters(nodes.at("updater").at("params"), params);
        if (!compiled)
        {
            const auto &settings = nodes.at("objective").at("params");
            p_objective.emplace(settings.contains("objective_function")
                                    ? parse_objective(settings.at("objective_function"), params.m_feamodel)
                                    : parse_objective_terms(settings, params.m_feamodel));
        }
        Controller task(text(m_document, "label"), text(m_document, "result_folder"), std::move(params),
                        std::move(solver), std::move(updater), std::move(*p_objective));
        if (!compiled)
        {
            if (std::filesystem::path(task.m_result_folder).is_absolute())
            {
                document["result_folder"] = "outputs/" + task.m_label;
            }
            history.m_definition = document.dump(2) + "\n";
            task.m_history = std::move(history);
        }
        return task;
    }

    std::string TaskParser::text(const Json &p_object, const std::string &p_key)
    {
        const auto &value = p_object.at(p_key);
        require(value.is_string() && !value.get_ref<const std::string &>().empty(), "Invalid " + p_key);
        return value.get<std::string>();
    }

    double TaskParser::positive(const Json &p_object, const std::string &p_key)
    {
        const auto &value = p_object.at(p_key);
        require(value.is_number() && value > 0 && std::isfinite(value.get<double>()), "Invalid " + p_key);
        return value.get<double>();
    }

    int TaskParser::count(const Json &p_object, const std::string &p_key)
    {
        const auto &value = p_object.at(p_key);
        require(value.is_number_integer() && value > 0 && value <= std::numeric_limits<int>::max(), "Invalid " + p_key);
        return value.get<int>();
    }

    std::array<double, 3> TaskParser::xyz(const Json &p_object, const std::string &p_key)
    {
        const auto &values = p_object.at(p_key);
        require(values.is_array() && values.size() == 3, "Expected three entries in " + p_key);
        for (const auto &value : values)
        {
            require(value.is_number() && std::isfinite(value.get<double>()), "Invalid coordinate in " + p_key);
        }
        return values.get<std::array<double, 3>>();
    }
}
