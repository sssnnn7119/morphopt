#include "optcore/modelparams/feaparams.h"

#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/contact.h"
#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/fea/reference_point.h"

namespace morphopt
{
    FEAParams::FEAParams(const Json &p_loads, const Json &p_steps, const GeometryParams &p_geometry)
    {
        using namespace detail;
        for (const auto &node : p_loads.at("children"))
        {
            require(text(node, "kind") == "fea_component", "Expected FEA component");
            const auto type = text(node.at("params"), "type");
            if (type == "ReferencePoint")
            {
                this->add_interface(std::make_unique<ReferencePoint>(node));
            }
            else if (type == "Pressure")
            {
                this->add_interface(std::make_unique<Pressure>(node, p_geometry));
            }
            else if (type == "ContactSelf")
            {
                this->add_interface(std::make_unique<SelfContact>(node, p_geometry));
            }
            else if (type == "Couple")
            {
                this->add_interface(std::make_unique<Couple>(node, p_geometry));
            }
            else if (type == "BoundaryCondition")
            {
                this->add_interface(std::make_unique<BoundaryCondition>(node, p_geometry));
            }
            else
            {
                throw std::invalid_argument("Unsupported FEA component: " + type);
            }
        }

        // A coupling can precede its reference point in the task.
        for (const auto &component : this->interfaces())
        {
            if (const auto *couple = dynamic_cast<const Couple *>(component.get()))
            {
                require(this->has_interface<ReferencePoint>(couple->m_rp_name),
                        "Unknown reference point for " + couple->m_name);
            }
        }
        const auto &steps = p_steps.at("params").at("step_values");
        require(steps.is_object() && !steps.empty(), "No load cases");
        for (const auto &[name, values] : steps.items())
        {
            this->add_step(name, values);
        }
    }

    void FEAParams::add_step(const std::string &p_name, const Json &p_values)
    {
        using namespace detail;
        require(!p_name.empty() && p_values.is_object() && !this->m_fea_steps_params.contains(p_name),
                "Invalid load case: " + p_name);
        std::map<std::string, std::vector<double>> step;
        for (const auto &component : this->interfaces())
        {
            step.emplace(component->m_name, component->m_values);
        }
        for (const auto &[name, values] : p_values.items())
        {
            require(step.contains(name), "Unknown load: " + name);
            auto &amplitudes = step.at(name);
            require(values.is_array() && values.size() == amplitudes.size(), "Invalid parameter count for " + name);
            for (std::size_t i = 0; i < values.size(); ++i)
            {
                require(values[i].is_number(), "Invalid amplitude for " + name);
                amplitudes[i] = values[i].get<double>();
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
