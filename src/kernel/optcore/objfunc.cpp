#include "optcore/objfunc.h"

#include "optcore/history.h"
#include "shapeopt/surfaces/npz.h"

#include <set>

namespace morphopt
{
    at::Tensor Displacement::operator()(const std::map<std::string, torchfea::StaticSensitivityState> &p_states) const
    {
        const auto &state = p_states.at(this->m_step);
        const auto &assembly = state.apply();
        const auto begin = assembly.get_rgc_slice(this->m_reference_point).first;
        return assembly.gc_to_rgc(state.m_gc).select(0, begin + this->m_component);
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
                    const auto &parameters = p_fea.m_work_conditions.at(step).m_load_parameters;
                    const auto it = parameters.find(load);
                    require(it != parameters.end() && index < static_cast<std::size_t>(it->second->m_values.numel()) &&
                                p_fea.interface(load).m_parameter_count > 0,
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

    DesignVariables ObjectiveFunction::design_gradient(const torchfea::AssemblyDefinition &p_definition,
                                                       const std::vector<torchfea::StaticResult> &p_results,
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
        if (m_python.empty())
        {
            const torchfea::StaticSensitivityAnalyzer analyzer(p_definition, p_results);
            DesignVariables bound;
            auto bind = [&](torchfea::AssemblyDefinition &model, const at::Tensor &design)
            {
                bound = unpack(design);
                p_apply(model, bound);
            };
            auto objective = [&](const States &states)
            {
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
                return result.m_value;
            };
            // This adjoint supports direct design terms even when no load Jacobians are requested.
            gradient = analyzer.get_jacobian_sensitivity(m_steps, m_loads, design, bind, objective);
        }
        else
        {
            if (!m_python_worker)
            {
                m_python_worker = std::make_unique<PythonVariables>();
            }
            auto model = p_definition;
            auto variables = unpack(design.requires_grad_(true));
            p_apply(model, variables);
            detail::require(model.get_model_hash() == p_definition.get_model_hash(),
                            "Design mapping changed the solved model");
            std::map<std::string, double> values;
            gradient = m_python_worker->evaluate(*this, p_folder, p_step, model, p_results, variables, design, values);
            this->m_value = 0.;
            for (const auto &[op, name] : this->m_terms)
            {
                const double term = op == '-' ? -values.at(name) : values.at(name);
                contributions.push_back(term);
                this->m_value += term;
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
        auto apply = [&](torchfea::AssemblyDefinition &model, const DesignVariables &design)
        { p_params.modify_assembly(design, model); };
        auto gradients = design_gradient(m_fe->get_definition(), m_fe->get_solver().get_results(),
                                         p_params.obtain_design_sensitivity_vars(), apply, p_folder, p_step);
        Arrays fields;
        for (const auto &item : gradients)
        {
            fields.emplace(item.key(), item.value());
        }
        save_npz(p_folder / ("design_gradient_" + std::to_string(p_step) + ".npz"), fields);
        return gradients;
    }

    void ObjectiveFunction::save(const std::filesystem::path &p_folder, int p_step,
                                 const std::vector<std::string> &p_steps) const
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
