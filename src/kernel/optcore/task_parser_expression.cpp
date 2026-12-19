#include "optcore/task_parser.h"
#include "optcore/modelparams/fea/reference_point.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace morphopt
{
    using detail::require;

    std::vector<std::pair<char, std::string>> TaskParser::parse_terms(const std::string &p_expression,
                                                                      const Json &p_variables)
    {
        std::vector<std::pair<char, std::string>> terms;
        std::size_t pos = p_expression.find_first_not_of(" \t\r\n");
        char op = '+';
        if (pos != std::string::npos && p_expression[pos] == '-')
        {
            op = p_expression[pos++];
        }
        std::set<std::string> used;
        while (true)
        {
            pos = p_expression.find_first_not_of(" \t\r\n", pos);
            require(pos != std::string::npos &&
                        (std::isalpha(static_cast<unsigned char>(p_expression[pos])) || p_expression[pos] == '_'),
                    "Expected variable in expression: " + p_expression);
            const auto begin = pos++;
            while (pos < p_expression.size() &&
                   (std::isalnum(static_cast<unsigned char>(p_expression[pos])) || p_expression[pos] == '_'))
            {
                ++pos;
            }
            const auto name = p_expression.substr(begin, pos - begin);
            require(p_variables.contains(name), "Unknown objective variable: " + name);
            used.insert(name);
            terms.emplace_back(op, name);
            pos = p_expression.find_first_not_of(" \t\r\n", pos);
            if (pos == std::string::npos)
            {
                break;
            }
            op = p_expression[pos++];
            require(op == '+' || op == '-', "Only scalar + and - are implemented");
        }

        for (const auto &[name, variable] : p_variables.items())
        {
            require(used.contains(name), "Unused objective variable: " + name);
        }
        return terms;
    }

    ObjectiveFunction TaskParser::parse_objective(const Json &p_definition, const FEAParams &p_fea)
    {
        const auto &variables = p_definition.at("variables");
        require(variables.is_object() && !variables.empty(), "Missing objective variables");
        const auto expression = text(p_definition, "expression");
        auto terms = parse_terms(expression, variables);
        std::vector<std::string> steps, loads;
        std::map<std::string, Displacement> displacements;
        std::map<std::string, PythonVariable> python;
        auto append = [](auto &p_names, const std::string &p_name)
        {
            if (std::ranges::find(p_names, p_name) == p_names.end())
            {
                p_names.push_back(p_name);
            }
        };
        for (const auto &[name, variable] : variables.items())
        {
            const auto type = text(variable, "type");
            if (type == "displacement")
            {
                const std::array<std::string, 6> components{"ux", "uy", "uz", "rx", "ry", "rz"};
                const auto component = std::ranges::find(components, text(variable, "component"));
                require(component != components.end(), "Invalid component: " + name);
                const auto step = text(variable, "step");
                const auto point = text(variable, "reference_point");
                require(p_fea.has_interface<ReferencePoint>(point), "Unknown reference point: " + point);
                append(steps, step);
                displacements.emplace(name,
                                      Displacement{step, point, static_cast<int>(component - components.begin())});
            }
            else if (type == "python")
            {
                PythonVariable callback;
                callback.m_function = text(variable, "function");
                callback.m_source = text(variable, "source");
                require(!variable.contains("file"), "Only inline Python variables are supported");
                variable.at("steps").get_to(callback.m_steps);
                std::set<std::string> seen_steps;
                require(!callback.m_steps.empty(), "Expected distinct steps: " + name);
                for (const auto &step : callback.m_steps)
                {
                    require(seen_steps.insert(step).second, "Expected distinct steps: " + name);
                    append(steps, step);
                }
                std::set<std::pair<std::string, std::size_t>> seen_loads;
                const auto &parameters = variable.at("loads");
                require(parameters.is_array(), "Expected loads array: " + name);
                for (const auto &pair : parameters)
                {
                    require(pair.is_array() && pair.size() == 2 && pair.at(0).is_string() &&
                                pair.at(1).is_number_integer(),
                            "Expected [load, index] in " + name);
                    const auto load = pair.at(0).get<std::string>();
                    require(pair.at(1) >= 0, "Invalid load parameter: " + load);
                    const auto index = pair.at(1).get<std::size_t>();
                    require(seen_loads.emplace(load, index).second, "Repeated load parameter: " + load);
                    callback.m_loads.emplace_back(load, index);
                    append(loads, load);
                }
                python.emplace(name, std::move(callback));
            }
            else
            {
                throw std::invalid_argument("Unsupported variable type: " + type);
            }
        }
        if (!python.empty())
        {
            ObjectiveFunction objective(std::move(steps), std::move(python), std::move(loads), std::move(displacements),
                                        std::move(terms));
            objective.m_expression = expression;
            return objective;
        }

        // Resolve each name once. Capture only owned data so the parser can be destroyed before the solve.
        std::vector<Displacement> responses;
        std::vector<std::pair<char, std::size_t>> operations;
        std::map<std::string, std::size_t> indices;
        for (const auto &[op, name] : terms)
        {
            const auto [it, inserted] = indices.emplace(name, responses.size());
            if (inserted)
            {
                responses.push_back(displacements.at(name));
            }
            operations.emplace_back(op, it->second);
        }
        auto function = [responses = std::move(responses), operations = std::move(operations)](
                            const ObjectiveFunction::States &p_states, const DesignVariables &)
        {
            std::vector<at::Tensor> values;
            values.reserve(responses.size());
            for (const auto &response : responses)
            {
                values.push_back(response(p_states));
            }
            at::Tensor total;
            std::vector<double> contributions;
            contributions.reserve(operations.size());
            for (const auto &[op, index] : operations)
            {
                const auto term = op == '-' ? -values[index] : values[index];
                contributions.push_back(term.item<double>());
                total = total.defined() ? total + term : term;
            }
            return ObjectiveFunction::Result(std::move(total), std::move(contributions));
        };
        ObjectiveFunction objective(std::move(steps), std::move(function));
        objective.m_expression = expression;
        return objective;
    }
}
