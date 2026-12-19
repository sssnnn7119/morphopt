#include "optcore/modelparams/feaparams.h"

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

    void FEAParams::add_step(torchfea::WorkCondition p_step)
    {
        using detail::require;
        const auto &name = p_step.m_name;
        require(name.find_first_not_of(" \t\n\r\v\f") != std::string::npos &&
                    name.find_first_of("/\\\0", 0, 3) == std::string::npos && !this->m_work_conditions.contains(name),
                "Invalid load case: " + name);
        for (const auto &[load, parameters] : p_step.m_load_parameters)
        {
            require(this->has_interface(load), "Unknown load: " + load);
            const auto &defaults = this->interface(load).m_default_parameters;
            require(defaults && parameters && parameters->get_type() == defaults->get_type(),
                    "Invalid load parameters for " + load);
            parameters->check_values();
            require(parameters->m_values.isfinite().all().item<bool>(), "Invalid amplitude for " + load);
        }
        for (const auto &component : this->interfaces())
        {
            if (component->m_default_parameters)
            {
                p_step.m_load_parameters.try_emplace(component->m_name, component->m_default_parameters);
            }
        }
        this->m_steps.push_back(name);
        this->m_work_conditions.emplace(this->m_steps.back(), std::move(p_step));
    }

    void FEAParams::add_to_assembly(torchfea::AssemblyDefinition &p_assembly) const
    {
        for (const auto &component : this->interfaces())
        {
            component->add_to_assembly(p_assembly);
        }
    }
}
