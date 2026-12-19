#include "optcore/modelparams/feaparams.h"

#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/reference_point.h"
#include <cmath>

namespace morphopt
{
    void FEAParams::add_component(std::unique_ptr<BaseFEAComponent> p_component)
    {
        detail::require(m_steps.empty(), "Register components before defining load cases");
        add_interface(std::move(p_component));
    }

    void FEAParams::validate(const GeometryParams &p_geometry) const
    {
        using namespace detail;
        require(!m_steps.empty(), "No load cases");
        for (const auto &component : this->interfaces())
        {
            component->validate(p_geometry);
            if (const auto *couple = dynamic_cast<const Couple *>(component.get()))
            {
                require(this->has_interface<ReferencePoint>(couple->m_rp_name),
                        "Unknown reference point for " + couple->m_name);
            }
        }
    }

    void FEAParams::add_step(const std::string &p_name, const StepValues &p_values)
    {
        using namespace detail;
        require(!p_name.empty() && !this->m_fea_steps_params.contains(p_name), "Invalid load case: " + p_name);
        StepValues step;
        for (const auto &component : this->interfaces())
        {
            step.emplace(component->m_name, component->m_values);
        }
        for (const auto &[name, values] : p_values)
        {
            require(step.contains(name), "Unknown load: " + name);
            auto &amplitudes = step.at(name);
            require(values.size() == amplitudes.size(), "Invalid parameter count for " + name);
            for (std::size_t i = 0; i < values.size(); ++i)
            {
                require(std::isfinite(values[i]), "Invalid amplitude for " + name);
                amplitudes[i] = values[i];
            }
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
