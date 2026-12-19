#pragma once

#include "optcore/modelparams/baseparam.h"

#include <array>
#include <cstdint>
#include <string>

namespace morphopt
{
    using Point = std::array<double, 3>;
    using Face = std::array<std::int32_t, 3>;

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
        BaseSurface(const std::string &p_name, bool p_updatable);
    };

    /// Surface whose geometry is parameterized by a control mesh.
    class ControlPointSurface : public BaseSurface
    {
    public:
        double m_init_size; ///< Initial control spacing and reference sampling size.

    protected:
        /// Set the common properties of a control surface.
        ///
        /// @param[in] p_name Part-local surface name.
        /// @param[in] p_updatable Include control points in shape updates.
        /// @param[in] p_size Target spacing in model units.
        ControlPointSurface(const std::string &p_name, bool p_updatable, double p_size);
    };
}
