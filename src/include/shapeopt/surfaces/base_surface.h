#pragma once

#include "optcore/modelparams/base_model_component.h"

#include <string>

namespace morphopt
{
    /// Common selection state of a boundary surface.
    class BaseSurface : public BaseModelComponent
    {
    public:
        bool m_is_follower = false; ///< Coordinates are determined by another surface.
        bool m_is_updatable;        ///< Include this surface in the design variables.

    protected:
        /// Assign the part-local surface name and update flag.
        ///
        /// @param[in] p_name Name determined by surface order.
        /// @param[in] p_updatable Whether the surface participates in shape updates.
        BaseSurface(const std::string &p_name, bool p_updatable)
            : BaseModelComponent(p_name), m_is_updatable(p_updatable)
        {
        }
    };

    /// Surface whose geometry is parameterized by a control mesh.
    class ControlPointSurface : public BaseSurface
    {
    protected:
        using BaseSurface::BaseSurface;
    };
}
