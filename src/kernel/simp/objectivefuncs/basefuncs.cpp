#include "simp/objectivefuncs/basefuncs.h"

#include <utility>

namespace morphopt
{
    MaterialObjective::MaterialObjective(std::string p_name) : m_name(std::move(p_name))
    {
    }

    MaterialConstraint::MaterialConstraint(std::string p_name) : m_name(std::move(p_name))
    {
    }
}
