#include "optcore/objfunc.h"

#include "utils/npz.h"
#include "utils/platform.h"
#include "utils/tensor.h"
#include "utils/validation.h"

#include <set>

namespace morphopt
{
    ObjectiveFunction::ObjectiveFunction(std::vector<std::string> p_steps, std::vector<std::string> p_loads)
        : ObjectiveFunction(
              std::move(p_steps), [this](const States &states, const DesignVariables &design)
              { return objective_function(states, design); }, std::move(p_loads))
    {
    }

    ObjectiveFunction::Result ObjectiveFunction::objective_function(const States &, const DesignVariables &) const
    {
        throw std::logic_error("Implement objective_function for a class-defined objective");
    }

    ObjectiveFunction::ObjectiveFunction(std::vector<std::string> p_steps, Function p_function,
                                         std::vector<std::string> p_loads)
        : m_expression(std::move(p_function)), m_steps(std::move(p_steps)), m_loads(std::move(p_loads))
    {
    }

    ObjectiveFunction::ObjectiveFunction(std::vector<std::string> p_steps, Variables p_variables,
                                         std::string p_expression)
        : m_variables(std::move(p_variables)), m_steps(std::move(p_steps))
    {
        detail::require(!m_variables.empty(), "Missing objective variables");
        std::vector<std::string> names;
        for (const auto &[name, variable] : m_variables)
        {
            detail::require(variable != nullptr, "Unbound objective variable: " + name);
            names.push_back(name);
        }
        m_expression = Expression(p_expression, names);
    }

    ObjectiveVariable::Bindings ObjectiveFunction::bind_variables()
    {
        ObjectiveVariable::Bindings bindings;
        for (const auto &[name, variable] : m_variables)
        {
            variable->bind(name, bindings);
        }
        for (const auto &[name, observation] : m_observations)
        {
            // History labels can match expression identifiers without shadowing them.
            observation->bind("#" + name, bindings);
            bindings.m_observations.push_back(name);
        }
        if (!bindings.m_request.empty() && !m_python)
        {
            m_python = std::make_unique<PythonVariable::Session>();
        }
        return bindings;
    }

    void ObjectiveFunction::check_callbacks()
    {
        if (const auto bindings = bind_variables(); !bindings.m_request.empty())
        {
            m_python->run(bindings.m_request);
        }
    }

    void ObjectiveFunction::validate(const FEAParams &p_fea) const
    {
        using namespace detail;
        require(!m_steps.empty(), "Missing objective steps");
        std::set<std::string> steps, loads;
        for (const auto &step : m_steps)
        {
            require(p_fea.m_work_conditions.contains(step), "Unknown objective step: " + step);
            require(steps.insert(step).second, "Repeated objective step: " + step);
        }
        for (const auto &[name, variable] : m_variables)
        {
            variable->validate(p_fea);
        }
        for (const auto &[name, observation] : m_observations)
        {
            observation->validate(p_fea);
        }
        for (const auto &load : m_loads)
        {
            require(p_fea.has_interface(load) && p_fea.interface(load).m_parameter_count > 0,
                    "Unknown objective load: " + load);
            require(loads.insert(load).second, "Repeated objective load: " + load);
        }
    }

    Json ObjectiveFunction::get_metrics(const Result &p_result) const
    {
        auto metrics = Json::object();
        for (const auto &[name, value] : p_result.m_measurements)
        {
            metrics[name] = value;
        }
        return metrics;
    }

    void ObjectiveFunction::record(const Result &p_result)
    {
        m_value = p_result.m_value.item<double>();
        m_metrics = get_metrics(p_result);
        if (p_result.m_contributions.empty())
        {
            m_metrics["objective_0"] = m_value;
        }
        for (std::size_t i = 0; i < p_result.m_contributions.size(); ++i)
        {
            m_metrics["objective_" + std::to_string(i)] = p_result.m_contributions[i];
        }
    }

    DesignVariables ObjectiveFunction::design_gradient(const torchfea::api::AssemblyDefinitionView &p_definition,
                                                       const std::vector<torchfea::api::StaticResult> &p_results,
                                                       const DesignVariables &p_design, const ApplyDesign &p_apply,
                                                       const std::filesystem::path &p_folder, int p_step)
    {
        auto bindings = bind_variables();
        const auto columns = bindings.jacobian_columns(p_results, m_steps, m_loads);
        const ObjectiveVariable::DesignLayout layout{p_design};
        torchfea::api::StaticSensitivityAnalyzer analyzer(p_definition);
        for (const auto &result : p_results)
        {
            analyzer.add_result(result);
        }

        DesignVariables bound;
        Function function;
        auto bind = [&](torchfea::api::AssemblyDefinition &model, const torchfea::api::Tensor &leaf)
        {
            bound = layout.unpack(to_aten(leaf));
            model.assign(p_apply(model.clone(), bound));
            Expression::Batch batch;
            if (!bindings.m_request.empty())
            {
                batch = m_python->bind(bindings, model, p_folder / ("femodel_" + std::to_string(p_step) + ".tfea"));
            }
            function =
                m_expression.bind(std::move(bindings.m_scalars), std::move(bindings.m_observations), std::move(batch));
        };
        Result result;
        auto objective = [&](std::span<const torchfea::api::StaticSensitivityState> equilibria)
        {
            States states;
            for (std::size_t i = 0; i < equilibria.size(); ++i)
            {
                states.emplace(m_steps[i], equilibria[i]);
            }
            result = function(states, bound);
            const auto &value = result.m_value;
            detail::require(value.defined() && value.is_floating_point() && value.numel() == 1,
                            "Objective must return a floating scalar");
            return to_torchfea(value);
        };
        const auto gradient = to_aten(
            analyzer.get_jacobian_column_sensitivity(m_steps, columns, to_torchfea(layout.m_flat), bind, objective));
        detail::require(std::isfinite(result.m_value.item<double>()) && gradient.sizes() == layout.m_flat.sizes() &&
                            gradient.scalar_type() == at::kDouble && gradient.isfinite().all().item<bool>(),
                        "Invalid objective or design gradient");
        record(result);
        return layout.unpack(gradient);
    }

    DesignVariables ObjectiveFunction::sensitivity_analysis(const Params &p_params,
                                                            const std::filesystem::path &p_folder, int p_step)
    {
        auto apply = [&](torchfea::api::AssemblyDefinition model, const DesignVariables &design)
        { return p_params.modify_assembly(design, std::move(model)); };
        std::vector<torchfea::api::StaticResult> results;
        const auto solver = this->m_fe->get_solver();
        for (const auto &step : this->m_steps)
        {
            results.push_back(solver.get_result(step));
        }
        auto gradients = design_gradient(m_fe->get_definition(), results, p_params.obtain_design_sensitivity_vars(),
                                         apply, p_folder, p_step);
        Arrays fields;
        for (const auto &item : gradients)
        {
            fields.emplace(item.key(), item.value());
        }
        save_npz(p_folder / ("design_gradient_" + std::to_string(p_step) + ".npz"), fields);
        return gradients;
    }

    void ObjectiveFunction::save(const std::filesystem::path &p_folder, int p_step,
                                 const std::vector<std::string> &p_steps)
    {
        const auto step = std::to_string(p_step);
        m_fe->save_model(detail::utf8(p_folder / ("femodel_" + step + ".tfea")));
        for (const auto &key : p_steps)
        {
            m_fe->get_solver().get_result(key).save(
                detail::utf8(p_folder / ("result_" + key + "_iter_" + step + ".tres")));
        }
        detail::publish(p_folder / "load_cases.json", Json(p_steps).dump());
    }
}
