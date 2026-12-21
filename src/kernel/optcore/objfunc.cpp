#include "optcore/objfunc.h"

#include "utils/npz.h"
#include "utils/platform.h"
#include "utils/tensor.h"
#include "utils/validation.h"

#include <set>

namespace morphopt
{
    at::Tensor Displacement::operator()(
        const std::map<std::string, torchfea::api::StaticSensitivityState> &p_states) const
    {
        const auto &state = p_states.at(this->m_step);
        const auto &assembly = state.apply();
        const auto begin = assembly.get_rgc_slice(this->m_reference_point).first;
        return to_aten(assembly.gc_to_rgc(state.get_gc())).select(0, begin + this->m_component);
    }

    ObjectiveFunction::ObjectiveFunction(std::vector<std::string> p_steps, Function p_function,
                                         std::vector<std::string> p_loads)
        : m_expression("C++"), m_steps(std::move(p_steps)), m_loads(std::move(p_loads)),
          m_function(std::move(p_function))
    {
        detail::require(static_cast<bool>(m_function), "Missing C++ objective");
    }

    ObjectiveFunction::ObjectiveFunction(std::vector<std::string> p_steps,
                                         std::map<std::string, PythonVariable> p_python,
                                         std::map<std::string, Displacement> p_displacements,
                                         std::vector<std::pair<char, std::string>> p_terms)
        : m_python(std::move(p_python)), m_displacements(std::move(p_displacements)), m_steps(std::move(p_steps)),
          m_terms(std::move(p_terms))
    {
        detail::require(!m_python.empty() && !m_terms.empty(), "Incomplete Python objective");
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
        for (const auto &[name, callback] : m_python)
        {
            for (const auto &[load, index] : callback.m_loads)
            {
                for (const auto &step : callback.m_steps)
                {
                    require(p_fea.has_interface(load) && p_fea.interface(load).m_parameter_count > 0,
                            "Invalid load parameter: " + load);
                    const auto parameters = p_fea.m_work_conditions.at(step).get_load_parameters(load);
                    require(index < static_cast<std::size_t>(load_parameter_values(parameters).numel()),
                            "Invalid load parameter: " + load);
                }
            }
        }
        for (const auto &load : m_loads)
        {
            require(p_fea.has_interface(load) && p_fea.interface(load).m_parameter_count > 0,
                    "Unknown objective load: " + load);
            require(loads.insert(load).second, "Repeated objective load: " + load);
        }
    }

    DesignVariables ObjectiveFunction::design_gradient(const torchfea::api::AssemblyDefinitionView &p_definition,
                                                       const std::vector<torchfea::api::StaticResult> &p_results,
                                                       const DesignVariables &p_design, const ApplyDesign &p_apply,
                                                       const std::filesystem::path &p_folder, int p_step)
    {
        detail::require(!p_design.is_empty(), "No active design variables");
        std::vector<at::Tensor> blocks;
        for (const auto &item : p_design)
        {
            const auto &value = item.value();
            detail::require(value.is_floating_point() && value.numel() > 0, "Invalid design block: " + item.key());
            blocks.push_back(value.detach().cpu().to(at::kDouble).flatten());
        }
        auto design = at::cat(blocks);
        detail::require(design.isfinite().all().item<bool>(), "Nonfinite design");
        // TorchFEA owns one flat leaf. Every component receives a differentiable
        // view on it, including when several assembly fields depend on the same block.
        auto unpack = [&](const at::Tensor &vector)
        {
            DesignVariables views;
            int64_t offset = 0;
            for (const auto &item : p_design)
            {
                const auto &value = item.value();
                views.insert(item.key(), vector.narrow(0, offset, value.numel()).view_as(value).to(value.options()));
                offset += value.numel();
            }
            return views;
        };
        std::vector<double> contributions;
        this->m_metrics = Json::object();
        at::Tensor gradient;
        this->m_value = 0.;
        if (m_function)
        {
            torchfea::api::StaticSensitivityAnalyzer analyzer(p_definition);
            for (const auto &result : p_results)
            {
                analyzer.add_result(result);
            }
            DesignVariables bound;
            auto bind = [&](torchfea::api::AssemblyDefinition &model, const torchfea::api::Tensor &leaf)
            {
                bound = unpack(to_aten(leaf));
                // TorchFEA owns the callback target. Publish the completed design only after all mappings succeed.
                model.assign(p_apply(model.clone(), bound));
            };
            auto objective = [&](std::span<const torchfea::api::StaticSensitivityState> equilibria)
            {
                States states;
                for (std::size_t i = 0; i < equilibria.size(); ++i)
                {
                    states.emplace(this->m_steps[i], equilibria[i]);
                }
                auto result = this->m_function(states, bound);
                detail::require(result.m_value.defined() && result.m_value.is_floating_point() &&
                                    result.m_value.numel() == 1,
                                "Objective must return a floating scalar");
                this->m_value = result.m_value.item<double>();
                contributions = std::move(result.m_contributions);
                for (const auto &[name, value] : result.m_measurements)
                {
                    this->m_metrics[name] = value;
                }
                return to_torchfea(result.m_value);
            };
            // This adjoint supports direct design terms even when no load Jacobians are requested.
            gradient =
                to_aten(analyzer.get_jacobian_sensitivity(m_steps, m_loads, to_torchfea(design), bind, objective));
        }
        if (!m_python.empty())
        {
            if (!m_python_worker)
            {
                m_python_worker = std::make_unique<PythonVariables>();
            }
            auto variables = unpack(design.requires_grad_(true));
            const auto model = p_apply(p_definition.clone(), variables);
            detail::require(model.get_model_hash() == p_definition.get_model_hash(),
                            "Design mapping changed the solved model");
            auto result = m_python_worker->evaluate(*this, p_folder, p_step, model, p_results, variables, design);
            gradient = gradient.defined() ? gradient + result.m_gradient : std::move(result.m_gradient);
            contributions.resize(m_terms.size());
            for (std::size_t i = 0; i < m_terms.size(); ++i)
            {
                const auto &[op, name] = m_terms[i];
                if (m_python.contains(name) || m_displacements.contains(name))
                {
                    const auto value = result.m_values.at(name);
                    contributions[i] = op == '-' ? -value : value;
                    this->m_value += contributions[i];
                }
            }
            for (const auto &name : m_metric_names)
            {
                m_metrics[name] = result.m_values.at("#" + name);
            }
        }
        detail::require(std::isfinite(m_value) && gradient.sizes() == design.sizes() &&
                            gradient.scalar_type() == at::kDouble && gradient.isfinite().all().item<bool>(),
                        "Invalid objective or design gradient");
        if (contributions.empty())
        {
            contributions.push_back(this->m_value);
        }
        for (std::size_t i = 0; i < contributions.size(); ++i)
        {
            this->m_metrics["objective_" + std::to_string(i)] = contributions[i];
        }
        return unpack(gradient);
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
