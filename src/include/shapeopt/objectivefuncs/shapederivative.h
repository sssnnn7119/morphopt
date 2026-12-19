#pragma once

#include "optcore/task.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

namespace morphopt
{
    /// First-order approximation based on the current shape sensitivity.
    struct ShapeDerivative : BaseObjective
    {
        /// Accept the parameter-free first-order objective.
        ///
        /// @param[in] p_settings Objective parameters.
        explicit ShapeDerivative(const Json &p_settings)
        {
            detail::require(p_settings.is_object() && p_settings.empty(), "ShapeDerivative expects no parameters");
        }

        /// Contract the control displacement with the projected physical sensitivity.
        ///
        /// @param[in] p_values Trial controls and reference geometry.
        /// @return First-order physical change.
        at::Tensor operator()(const GeometryValues &p_values) const override;
    };
}
