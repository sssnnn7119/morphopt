#include "optcore/task_parser.h"

#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/fea/spring.h"
#include "optcore/workspace.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace morphopt
{
    ObjectiveFunction TaskParser::parse_objective_terms(const Json &p_settings, const FEAParams &p_fea)
    {
        using detail::require;
        using Scalar = std::function<at::Tensor(const ObjectiveFunction::States &)>;
        const auto &terms = p_settings.at("objective_terms");
        require(terms.is_array() && !terms.empty(), "Missing objective terms");
        std::vector<Scalar> functions;
        std::vector<std::pair<std::string, Displacement>> measurements;
        std::set<std::string> names;
        std::vector<std::string> loads;
        auto request = [&](const std::string &p_load)
        {
            if (std::ranges::find(loads, p_load) == loads.end())
            {
                loads.push_back(p_load);
            }
        };
        for (const auto &load : p_settings.value("jacobian_needed", std::vector<std::string>{}))
        {
            request(load);
        }
        auto displacement = [&](const Json &p_term) -> std::optional<Displacement>
        {
            const auto step = p_term.value("step_name", "");
            const auto point = p_term.value("reference_point_name", "");
            const std::array<std::string_view, 6> components{"ux", "uy", "uz", "rx", "ry", "rz"};
            const auto name = p_term.value("component", "");
            const auto component = std::ranges::find(components, name);
            if (!p_fea.m_fea_steps_params.contains(step) || !p_fea.has_interface<ReferencePoint>(point) ||
                component == components.end())
            {
                return std::nullopt;
            }
            return Displacement{step, point, static_cast<int>(component - components.begin())};
        };
        bool positive_weight = false;
        std::string expression;
        for (const auto &term : terms)
        {
            const auto type = text(term, "type");
            const auto weight = term.value("weight", 1.);
            require(std::isfinite(weight) && weight >= 0., "Invalid objective weight");
            positive_weight |= weight > 0.;
            names.insert("objective_" + std::to_string(functions.size()));
            if (!expression.empty())
            {
                expression += " + ";
            }
            if (type == "displacement")
            {
                const auto response = displacement(term);
                require(response.has_value(), "Invalid displacement objective: " + term.dump());
                const auto direction = term.value("direction", "target");
                require(direction == "target" || direction == "maximize" || direction == "minimize",
                        "Unknown displacement direction: " + direction);
                const double target = direction == "target" ? term.value("target", 0.) : 0.;
                const double coefficient = direction == "maximize" ? -weight : weight;
                functions.emplace_back(
                    [response = *response, coefficient, target,
                     squared = direction == "target"](const ObjectiveFunction::States &p_states)
                    {
                        auto value = response(p_states);
                        return coefficient * (squared ? (value - target).square() : value);
                    });
                expression += direction + "(" + response->m_step + ", " + response->m_reference_point + ", " +
                              text(term, "component") + ")";
            }
            else if (type == "workspace")
            {
                static const std::map<std::string, Workspace::Kind> kinds{
                    {"workspace_plane", Workspace::Kind::Plane},
                    {"workspace_space", Workspace::Kind::Space},
                    {"workspace_rotation", Workspace::Kind::Rotation},
                    {"workspace_pose", Workspace::Kind::Pose}};
                const auto kind = term.value("kind", "workspace_plane");
                require(kinds.contains(kind), "Unknown workspace kind: " + kind);
                const auto scale = term.value("normalization", 1.);
                require(std::isfinite(scale) && scale > 0., "Workspace normalization must be positive");
                std::vector<Workspace::Input> inputs;
                std::set<std::pair<std::string, int64_t>> seen;
                for (const auto &entry : term.at("inputs"))
                {
                    Workspace::Input input{positive(entry, "upper"), {}};
                    for (const auto &parameter : entry.at("parameters"))
                    {
                        require(parameter.is_array() && parameter.size() == 2 && parameter[0].is_string() &&
                                    parameter[1].is_number_integer(),
                                "Expected workspace [load, index]");
                        const auto load = parameter[0].get<std::string>();
                        const auto index = parameter[1].get<int64_t>();
                        require(p_fea.has_interface(load) && index >= 0 &&
                                    static_cast<std::size_t>(index) < p_fea.interface(load).m_values.size(),
                                "Invalid workspace load parameter: " + load);
                        require(seen.emplace(load, index).second, "Repeated workspace load parameter: " + load);
                        const auto column = p_fea.has_interface<SpringToGround>(load)
                                                ? SpringToGround::m_jacobian_columns[index]
                                                : index;
                        input.m_parameters.emplace_back(load, column);
                        request(load);
                    }
                    inputs.push_back(std::move(input));
                }
                auto steps = term.at("case_names").get<std::vector<std::string>>();
                for (const auto &step : steps)
                {
                    require(p_fea.m_fea_steps_params.contains(step), "Unknown workspace case: " + step);
                }
                const int order = term.contains("gauss_order") ? count(term, "gauss_order") : 2;
                const auto point = text(term, "reference_point_name");
                require(p_fea.has_interface<ReferencePoint>(point), "Unknown reference point: " + point);
                Workspace workspace(kinds.at(kind), point, std::move(inputs), std::move(steps), order);
                functions.emplace_back(
                    [workspace = std::move(workspace), weight, scale](const ObjectiveFunction::States &p_states)
                    { return -weight * workspace(p_states) / scale; });
                expression += kind + "(" + point + ")";
            }
            else
            {
                throw std::invalid_argument("Unsupported objective term: " + type);
            }
        }
        require(positive_weight, "Expected a positive objective weight");
        for (const auto &term : p_settings.value("metrics_terms", Json::array()))
        {
            require(text(term, "type") == "displacement", "Unsupported metric term");
            // Optional editor entries may still be missing their step, point or component.
            const auto response = displacement(term);
            if (!response)
            {
                continue;
            }
            auto name = term.value("name", "");
            if (name.empty())
            {
                name = std::to_string(measurements.size());
            }
            require(names.insert(name).second, "Duplicate metric: " + name);
            measurements.emplace_back(name, *response);
        }
        auto function = [functions = std::move(functions), measurements = std::move(measurements)](
                            const ObjectiveFunction::States &p_states, const DesignVariables &)
        {
            at::Tensor total;
            std::vector<double> contributions;
            for (const auto &evaluate : functions)
            {
                auto value = evaluate(p_states);
                contributions.push_back(value.item<double>());
                total = total.defined() ? total + value : value;
            }
            ObjectiveFunction::Result result(std::move(total), std::move(contributions));
            for (const auto &[name, response] : measurements)
            {
                result.m_measurements.emplace_back(name, response(p_states).item<double>());
            }
            return result;
        };
        ObjectiveFunction objective(p_fea.m_steps, std::move(function), std::move(loads));
        objective.m_expression = std::move(expression);
        return objective;
    }
}
