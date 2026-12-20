#include "shapeopt/objectivefuncs/basefuncs.h"

namespace morphopt
{
    BaseConstraints::~BaseConstraints() = default;

    bool BaseConstraints::requires_curvature() const
    {
        return false;
    }

    BaseObjective::~BaseObjective() = default;
}
