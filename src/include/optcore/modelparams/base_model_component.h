#pragma once

#include "optcore/validation.h"

#include <ATen/core/Tensor.h>
#include <string>
#include <utility>

namespace torchfea
{
    struct AssemblyDefinition;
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

        /// Collect the current independent coordinates for the adjoint.
        /// @return Component design tensor or an undefined tensor for a fixed component.
        virtual at::Tensor obtain_design_sensitivity_vars() const { return {}; }

        /// Bind a differentiable design to the temporary assembly at the solved point.
        /// @param[in] p_design Component variables in their original shape.
        /// @param[in,out] p_model Local TorchFEA definition.
        virtual void modify_assembly([[maybe_unused]] const at::Tensor &p_design,
                                     [[maybe_unused]] torchfea::AssemblyDefinition &p_model) const
        {
            throw std::logic_error("Missing design mapping for " + m_name);
        }

    protected:
        /// Assign a generated registration name.
        ///
        /// @param[in] p_name Name assigned by the owning collection.
        explicit BaseModelComponent(std::string p_name) : m_name(std::move(p_name)) {}
    };
}
