#pragma once

#include "optcore/task.h"

#include <string>
#include <utility>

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
        explicit BaseModelComponent(std::string p_name) : m_name(std::move(p_name)) {}

        /// Read the registration name once.
        ///
        /// @param[in] p_node Named task node.
        explicit BaseModelComponent(const Json &p_node) : m_name(detail::text(p_node, "name")) {}
    };
}
