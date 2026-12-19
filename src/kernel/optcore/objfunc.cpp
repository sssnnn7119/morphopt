#include "optcore/objfunc.h"

#include "optcore/history.h"
#include "optcore/python_variable.h"
#include "shapeopt/boundary_part.h"
#include "optcore/modelparams/fea/reference_point.h"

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

    void ObjectiveFunction::sensitivity_analysis(Params &p_params, const PythonVariables &p_variables)
    {
        auto torchfea = py::module_::import("torchfea");
        auto &boundary = dynamic_cast<BoundaryPart &>(*p_params.m_geometry.interfaces().front());
        this->m_metrics = Json::object();
        py::object model = this->m_fe.attr("definition");
        auto analyzer =
            torchfea.attr("StaticSensitivityAnalyzer")(model, py::list(this->m_fe_results.attr("values")()));
        py::object design = model.attr("get_part")(boundary.m_name).attr("parameters").attr("nodes");
        auto bind = py::cpp_function(
            [&](py::object p_model, py::object p_nodes)
            {
                p_model.attr("get_part")(boundary.m_name).attr("parameters") = torchfea.attr("PartParameters")(p_nodes);
            });
        auto loss = py::cpp_function(
            [&](const py::dict &p_states)
            {
                auto value = p_variables.evaluate(p_states, &this->m_metrics);
                this->m_value = value.attr("item")().cast<double>();
                return value;
            });
        auto gradient = this->m_loads.empty() ? analyzer.attr("get_sensitivity")(this->m_steps, design, bind, loss)
                                              : analyzer.attr("get_jacobian_sensitivity")(this->m_steps, this->m_loads,
                                                                                          design, bind, loss);
        Array<double> nodes = gradient.attr("detach")().attr("cpu")().attr("numpy")();
        for (auto &mesh : boundary.m_meshes)
        {
            mesh.pullback(nodes);
        }
    }

    void ObjectiveFunction::save(const fs::path &p_folder, int p_step, const std::vector<std::string> &p_steps) const
    {
        const auto step = std::to_string(p_step);
        this->m_fe.attr("save_model")((p_folder / ("femodel_" + step + ".tfea")).string());
        for (const auto &key : p_steps)
        {
            this->m_fe_results[py::str(key)].attr("save")(
                (p_folder / ("result_" + key + "_iter_" + step + ".tres")).string());
        }
        detail::publish(p_folder / "load_cases.json", Json(p_steps).dump());
    }
}
