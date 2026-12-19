#include "optcore/modelparams/baseparam.h"

#include <stdexcept>

namespace morphopt
{
    BaseModelComponent::BaseModelComponent(std::string p_name) : m_name(std::move(p_name))
    {
    }

    at::Tensor BaseModelComponent::obtain_design_sensitivity_vars() const
    {
        return {};
    }

    void BaseModelComponent::modify_assembly(const at::Tensor &, torchfea::AssemblyDefinition &) const
    {
        throw std::logic_error("Missing design mapping for " + this->m_name);
    }
}
