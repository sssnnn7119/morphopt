#pragma once

#include "optcore/validation.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// First-order approximation based on the current shape sensitivity.
    struct ShapeDerivative : BaseObjective
    {
        /// Contract the control displacement with the projected physical sensitivity.
        ///
        /// @param[in] p_values Trial controls and reference geometry.
        /// @return First-order physical change.
        at::Tensor operator()(const GeometryValues &p_values) const override;
    };
}
