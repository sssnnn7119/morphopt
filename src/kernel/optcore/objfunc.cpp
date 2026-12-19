#include "optcore/objfunc.h"

#include "optcore/history.h"
#include "optcore/python_variable.h"
#include "shapeopt/boundary_part.h"
#include "optcore/modelparams/fea/reference_point.h"

#include <sensitivity/sensitivity_analyzer.h>
#include <algorithm>
#include <cctype>
#include <set>

namespace morphopt
{
    ObjectiveFunction::ObjectiveFunction(const Json &p_definition, const Params &p_params)
        : m_expression(detail::text(p_definition, "expression"))
    {
        using namespace detail;
        const auto &variables = p_definition.at("variables");
        require(variables.is_object() && !variables.empty(), "Missing objective variables");
        std::size_t pos = 0;
        pos = this->m_expression.find_first_not_of(" \t\r\n");
        char op = '+';
        if (pos != std::string::npos && this->m_expression[pos] == '-')
        {
            op = this->m_expression[pos++];
        }
        std::set<std::string> used;
        while (true)
        {
            pos = this->m_expression.find_first_not_of(" \t\r\n", pos);
            require(pos != std::string::npos && (std::isalpha(static_cast<unsigned char>(this->m_expression[pos])) ||
                                                 this->m_expression[pos] == '_'),
                    "Expected variable in expression: " + this->m_expression);
            const auto begin = pos++;
            while (
                pos < this->m_expression.size() &&
                (std::isalnum(static_cast<unsigned char>(this->m_expression[pos])) || this->m_expression[pos] == '_'))
            {
                ++pos;
            }
            const auto name = this->m_expression.substr(begin, pos - begin);
            require(variables.contains(name), "Unknown objective variable: " + name);
            used.insert(name);
            this->m_terms.emplace_back(op, name);
            pos = this->m_expression.find_first_not_of(" \t\r\n", pos);
            if (pos == std::string::npos)
            {
                break;
            }
            op = this->m_expression[pos++];
            require(op == '+' || op == '-', "Only scalar + and - are implemented");
        }

        const auto &fea = p_params.m_feamodel;
        for (const auto &[name, variable] : variables.items())
        {
            require(used.contains(name), "Unused objective variable: " + name);
            const auto type = text(variable, "type");
            std::vector<std::string> steps;
            if (type == "displacement")
            {
                const auto rp = text(variable, "reference_point");
                require(fea.has_interface<ReferencePoint>(rp), "Unknown reference point: " + rp);
                const std::array<std::string, 6> components{"ux", "uy", "uz", "rx", "ry", "rz"};
                const auto component = std::ranges::find(components, text(variable, "component"));
                require(component != components.end(), "Invalid component: " + name);
                steps.push_back(text(variable, "step"));
                this->m_displacements.emplace(
                    name, Displacement{steps.front(), rp, static_cast<int>(component - components.begin())});
            }
            else if (type == "python")
            {
                auto &callback = this->m_python[name];
                callback.m_function = text(variable, "function");
                callback.m_source = text(variable, "source");
                require(!variable.contains("file"), "Only inline Python variables are supported");
                variable.at("steps").get_to(steps);
                require(!steps.empty() && std::set<std::string>(steps.begin(), steps.end()).size() == steps.size(),
                        "Expected distinct steps: " + name);
                callback.m_steps = steps;
                const auto &loads = variable.at("loads");
                require(loads.is_array(), "Expected loads array: " + name);
                std::set<std::pair<std::string, std::size_t>> seen;
                for (const auto &pair : loads)
                {
                    require(pair.is_array() && pair.size() == 2 && pair.at(0).is_string() &&
                                pair.at(1).is_number_integer(),
                            "Expected [load, index] in " + name);
                    const auto load = pair.at(0).get<std::string>();
                    require(fea.has_interface(load) && pair.at(1) >= 0 &&
                                pair.at(1) < fea.interface(load).m_values.size(),
                            "Invalid load parameter: " + load);
                    const auto index = pair.at(1).get<std::size_t>();
                    require(seen.emplace(load, index).second, "Repeated load parameter: " + load);
                    callback.m_loads.emplace_back(load, index);
                    if (std::ranges::find(this->m_loads, load) == this->m_loads.end())
                    {
                        this->m_loads.push_back(load);
                    }
                }
            }
            else
            {
                throw std::invalid_argument("Unsupported variable type: " + type);
            }
            for (const auto &step : steps)
            {
                require(fea.m_fea_steps_params.contains(step), "Unknown objective step: " + step);
                if (std::ranges::find(this->m_steps, step) == this->m_steps.end())
                {
                    this->m_steps.push_back(step);
                }
            }
        }
    }

    at::Tensor ObjectiveFunction::design_gradient(const torchfea::AssemblyDefinition &p_definition,
                                                  const std::vector<torchfea::StaticResult> &p_results,
                                                  const std::string &p_part, const fs::path &p_folder, int p_step)
    {
        const auto &nodes = p_definition.get_parts().at(p_part)->m_parameters.m_nodes;
        std::map<std::string, double> values;
        at::Tensor gradient;
        if (m_python.empty())
        {
            const torchfea::StaticSensitivityAnalyzer analyzer(p_definition, p_results);
            auto bind = [&](torchfea::AssemblyDefinition &model, const at::Tensor &design)
            { model.set_part_parameters(p_part, torchfea::PartParameters(design)); };
            auto objective = [&](const std::map<std::string, torchfea::StaticSensitivityState> &states)
            {
                std::map<std::string, at::Tensor> responses;
                for (const auto &[name, variable] : m_displacements)
                {
                    const auto &state = states.at(variable.m_step);
                    const auto &assembly = state.apply();
                    const auto begin = assembly.get_rgc_slice(variable.m_reference_point).first;
                    auto response = assembly.gc_to_rgc(state.m_gc).select(0, begin + variable.m_component);
                    values[name] = response.item<double>();
                    responses.emplace(name, std::move(response));
                }
                return evaluate(responses);
            };
            gradient = analyzer.get_sensitivity(m_steps, nodes, bind, objective);
        }
        else
        {
            gradient = PythonVariables::evaluate(*this, p_folder, p_step, p_part, values);
        }
        m_value = evaluate(values);
        detail::require(std::isfinite(m_value) && gradient.sizes() == nodes.sizes() &&
                            gradient.scalar_type() == at::kDouble && gradient.isfinite().all().item<bool>(),
                        "Invalid objective or design gradient");
        m_metrics = Json::object();
        for (const auto &[op, name] : m_terms)
        {
            m_metrics["objective_" + std::to_string(m_metrics.size())] = (op == '-' ? -1 : 1) * values.at(name);
        }
        return gradient;
    }

    void ObjectiveFunction::sensitivity_analysis(Params &p_params, const fs::path &p_folder, int p_step)
    {
        auto &boundary = dynamic_cast<BoundaryPart &>(*p_params.m_geometry.interfaces().front());
        const auto gradient = design_gradient(m_fe->get_definition(), m_fe->get_solver().get_results(), boundary.m_name,
                                              p_folder, p_step);
        for (auto &mesh : boundary.m_meshes)
        {
            mesh.pullback(gradient);
        }
    }

    void ObjectiveFunction::save(const fs::path &p_folder, int p_step, const std::vector<std::string> &p_steps) const
    {
        const auto step = std::to_string(p_step);
        m_fe->save_model(p_folder / ("femodel_" + step + ".tfea"));
        for (const auto &key : p_steps)
        {
            m_fe->get_solver().get_result(key).save(p_folder / ("result_" + key + "_iter_" + step + ".tres"));
        }
        detail::publish(p_folder / "load_cases.json", Json(p_steps).dump());
    }
}
