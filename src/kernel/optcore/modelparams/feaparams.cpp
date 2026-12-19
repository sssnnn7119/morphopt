#include "optcore/modelparams/feaparams.h"

#include <algorithm>
#include <cmath>

namespace morphopt
{
    void FEAParams::add_component(std::unique_ptr<BaseFEAComponent> p_component)
    {
        detail::require(this->m_steps.empty(), "Register components before defining load cases");
        this->add_interface(std::move(p_component));
    }

    void FEAParams::validate(const GeometryParams &p_geometry) const
    {
        detail::require(!this->m_steps.empty(), "No load cases");
        for (const auto &component : this->interfaces())
        {
            component->validate(p_geometry, *this);
        }
    }

    void FEAParams::add_step(const std::string &p_name, const StepValues &p_values)
    {
        using detail::require;
        require(p_name.find_first_not_of(" \t\n\r\v\f") != std::string::npos &&
                    p_name.find_first_of("/\\\0", 0, 3) == std::string::npos &&
                    !this->m_fea_steps_params.contains(p_name),
                "Invalid load case: " + p_name);
        StepValues step;
        for (const auto &component : this->interfaces())
        {
            step.emplace(component->m_name, component->m_values);
        }
        for (const auto &[name, values] : p_values)
        {
            const auto item = step.find(name);
            require(item != step.end(), "Unknown load: " + name);
            require(values.size() == item->second.size(), "Invalid parameter count for " + name);
            require(std::ranges::all_of(values, [](double p_value) { return std::isfinite(p_value); }),
                    "Invalid amplitude for " + name);
            item->second = values;
        }
        this->m_fea_steps_params.emplace(p_name, std::move(step));
        this->m_steps.push_back(p_name);
    }

    std::unique_ptr<torchfea::FEAController> FEAParams::create_fea(torchfea::AssemblyDefinition p_assembly) const
    {
        auto fe = std::make_unique<torchfea::FEAController>(std::move(p_assembly));
        for (const auto &component : this->interfaces())
        {
            component->modify_fea(*fe);
        }
        return fe;
    }

    torchfea::WorkCondition FEAParams::work_condition(const std::string &p_step) const
    {
        torchfea::WorkCondition result{p_step, {}};
        const auto &values = this->m_fea_steps_params.at(p_step);
        for (const auto &component : this->interfaces())
        {
            if (auto parameters = component->load_parameters(values.at(component->m_name)))
            {
                result.m_load_parameters.emplace(component->m_name, std::move(parameters));
            }
        }
        return result;
    }
}
