#include "optcore/modelparams/feaparams.h"

#include "utils/tensor.h"
#include "utils/validation.h"

#include <ATen/ops/cat.h>

#include <set>

namespace morphopt
{
    at::Tensor load_parameter_values(const torchfea::api::LoadParameters &p_parameters)
    {
        const auto type = p_parameters.get_type();
        if (type == "Pressure")
        {
            return to_aten(p_parameters.get_pressure()).reshape({1});
        }
        if (type == "BodyForce")
        {
            return to_aten(p_parameters.get_body_force_density());
        }
        if (type == "ConcentrateForce")
        {
            return to_aten(p_parameters.get_concentrate_force());
        }
        if (type == "Moment")
        {
            return to_aten(p_parameters.get_moment());
        }
        // Optional spring lengths have no Jacobian column when inferred from the geometry.
        const auto pack = [](std::initializer_list<torchfea::api::Tensor> p_fields)
        {
            std::vector<at::Tensor> values;
            for (const auto &field : p_fields)
            {
                if (field)
                {
                    values.push_back(to_aten(field).reshape({-1}));
                }
            }
            return at::cat(values);
        };
        if (type == "PenaltyDof")
        {
            return pack({p_parameters.get_penalty_dof_k(), p_parameters.get_penalty_dof_target()});
        }
        if (type == "SpringRpPoint")
        {
            return pack({p_parameters.get_spring_rp_point_k(), p_parameters.get_spring_rp_point_rest_length(),
                         p_parameters.get_spring_rp_point_coordinates()});
        }
        if (type == "SpringRpRp")
        {
            return pack({p_parameters.get_spring_rp_rp_k(), p_parameters.get_spring_rp_rp_rest_length()});
        }
        if (type == "SphericalJoint")
        {
            return pack({p_parameters.get_penalty_joint_k(), p_parameters.get_penalty_joint_connection_point()});
        }
        if (type == "SingleDoFJoint")
        {
            return pack({p_parameters.get_penalty_joint_k(), p_parameters.get_penalty_joint_connection_point(),
                         p_parameters.get_single_dof_joint_free_direction()});
        }
        if (type == "Contact" || type == "ContactSelf")
        {
            return pack(
                {p_parameters.get_contact_base_penalty_distance_f(), p_parameters.get_contact_base_penalty_factor_f(),
                 p_parameters.get_contact_base_penalty_start_g(), p_parameters.get_contact_base_penalty_end_g(),
                 p_parameters.get_contact_base_penalty_threshold_h(), p_parameters.get_contact_base_penalty_ratio_h()});
        }
        throw std::invalid_argument("Unsupported load parameters: " + type);
    }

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

    void FEAParams::add_step(torchfea::api::WorkCondition p_step)
    {
        using detail::require;
        const auto name = p_step.get_name();
        require(name.find_first_not_of(" \t\n\r\v\f") != std::string::npos &&
                    name.find_first_of("/\\\0", 0, 3) == std::string::npos && !this->m_work_conditions.contains(name),
                "Invalid load case: " + name);
        std::set<std::string> supplied;
        const auto count = p_step.get_load_count();
        for (std::size_t i = 0; i < count; ++i)
        {
            auto load = p_step.get_load_name(i);
            require(this->has_interface(load), "Unknown load: " + load);
            const auto &defaults = this->interface(load).m_default_parameters;
            const auto parameters = p_step.get_load_parameters(load);
            require(defaults && parameters.get_type() == defaults->get_type(), "Invalid load parameters for " + load);
            require(load_parameter_values(parameters).isfinite().all().item<bool>(), "Invalid amplitude for " + load);
            supplied.insert(std::move(load));
        }
        for (const auto &component : this->interfaces())
        {
            if (component->m_default_parameters && !supplied.contains(component->m_name))
            {
                p_step.set_load_parameters(component->m_name, *component->m_default_parameters);
            }
        }
        this->m_steps.push_back(name);
        this->m_work_conditions.emplace(this->m_steps.back(), std::move(p_step));
    }

    torchfea::api::AssemblyDefinition FEAParams::add_to_assembly(torchfea::api::AssemblyDefinition p_assembly) const
    {
        for (const auto &component : this->interfaces())
        {
            p_assembly = component->add_to_assembly(std::move(p_assembly));
        }
        return p_assembly;
    }
}
