#pragma once

#include "optcore/validation.h"

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace morphopt
{
    /// Own named interfaces in their original registration order.
    ///
    /// @tparam Component Common base of the interfaces in this collection.
    /// @tparam Owner Owning pointer type for the registered components.
    template <typename Component, typename Owner = std::unique_ptr<Component>> class BaseParams
    {
    public:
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
