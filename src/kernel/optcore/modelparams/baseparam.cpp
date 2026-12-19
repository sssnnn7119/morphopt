#include "optcore/modelparams/baseparam.h"

namespace morphopt
{
    BaseModelComponent::BaseModelComponent(std::string p_name) : m_name(std::move(p_name))
    {
    }
}
