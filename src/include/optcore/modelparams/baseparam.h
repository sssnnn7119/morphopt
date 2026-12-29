#pragma once

#include "utils/validation.h"

#include <ATen/core/Tensor.h>

#include <concepts>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace torchfea::api
{
    class AssemblyDefinition;
}

namespace morphopt
{
    /// One named component of a geometry, FEA or material collection.
    class BaseModelComponent
    {
    public:
        const std::string m_name; ///< Registration name within the owning collection.

        /// Release a component through its collection's base type.
        virtual ~BaseModelComponent() = default;

    protected:
        /// Assign a generated registration name.
        ///
        /// @param[in] p_name Name assigned by the owning collection.
        explicit BaseModelComponent(std::string p_name);
    };

    /// Map a component's design variables to the local adjoint model.
    class DesignMapping
    {
    public:
        virtual ~DesignMapping() = default;

        /// Collect the current independent coordinates for the adjoint.
        ///
        /// @return Component design tensor or an undefined tensor when sensitivity is disabled.
        virtual at::Tensor obtain_design_sensitivity_vars() const = 0;

        /// Bind a differentiable design to the temporary assembly at the solved point.
        ///
        /// @param[in] p_design Component variables in their original shape.
        /// @param[in] p_model Local TorchFEA definition.
        /// @return Assembly with the differentiable design applied.
        [[nodiscard]] virtual torchfea::api::AssemblyDefinition modify_assembly(
            const at::Tensor &p_design, torchfea::api::AssemblyDefinition p_model) const = 0;
    };

    /// Own named interfaces in their original registration order.
    ///
    /// @tparam Component Common base of the interfaces in this collection.
    /// @tparam Owner Owning pointer type for the registered components.
    template <typename Component, typename Owner = std::unique_ptr<Component>> class BaseParams
    {
    public:
        virtual ~BaseParams() = default;

        /// Declare the components of this collection in registration order.
        virtual void define_interface() {}

        /// Access the collection in task order.
        ///
        /// @return Interfaces owned by this collection.
        [[nodiscard]] const auto &interfaces() const { return this->m_interfaces; }

        /// Access the registered owner without transferring it.
        ///
        /// @param[in] p_name Registration name.
        /// @return Owning pointer stored in the collection.
        [[nodiscard]] const Owner &interface_ptr(const std::string &p_name) const
        {
            return this->m_interfaces.at(this->m_indices.at(p_name));
        }

        /// Share a registered component with a typed updater, retaining its concrete implementation.
        /// @param[in] p_name Component name in this collection.
        /// @return The registered object, checked against the required component type.
        template <typename Type>
        [[nodiscard]] std::shared_ptr<Type> shared_interface(const std::string &p_name) const
            requires std::same_as<Owner, std::shared_ptr<Component>>
        {
            auto target = std::dynamic_pointer_cast<Type>(interface_ptr(p_name));
            detail::require(target != nullptr, "Unexpected component type: " + p_name);
            return target;
        }

        /// Look up a registered interface.
        ///
        /// @param[in] p_name Registration name.
        /// @return Component owned by this collection.
        [[nodiscard]] const Component &interface(const std::string &p_name) const
        {
            return *this->interface_ptr(p_name);
        }

        /// Bind a mutable runtime target by registration name.
        ///
        /// @param[in] p_name Registered component name.
        /// @return Component owned by this collection.
        [[nodiscard]] Component &interface(const std::string &p_name) { return *this->interface_ptr(p_name); }

        /// Check both the registration name and the requested component type.
        ///
        /// @tparam Type Expected interface class.
        /// @param[in] p_name Registration name.
        /// @return True for an existing component of the requested type.
        template <typename Type = Component> [[nodiscard]] bool has_interface(const std::string &p_name) const
        {
            const auto it = this->m_indices.find(p_name);
            return it != this->m_indices.end() && dynamic_cast<const Type *>(this->m_interfaces[it->second].get());
        }

    protected:
        /// Register one uniquely named component.
        ///
        /// @param[in] p_interface Owning pointer to store in this collection.
        /// @return Registered name.
        const std::string &add_interface(Owner p_interface)
        {
            detail::require(p_interface && !p_interface->m_name.empty(), "Missing component or name");
            const auto &name = p_interface->m_name;
            detail::require(this->m_indices.emplace(name, this->m_interfaces.size()).second,
                            "Duplicate interface: " + name);
            this->m_interfaces.push_back(std::move(p_interface));
            return name;
        }

    private:
        std::vector<Owner> m_interfaces;              ///< Insertion order used by the model.
        std::map<std::string, std::size_t> m_indices; ///< Name to position in m_interfaces.
    };
}
