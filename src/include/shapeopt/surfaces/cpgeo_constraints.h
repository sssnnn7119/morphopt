#pragma once

#include "optcore/validation.h"

#include <cstddef>
#include <string>

namespace morphopt
{
    /// Reflection plane for one control surface.
    struct CPGEOMirrorConstraint
    {
        std::size_t m_surface_index; ///< Zero-based index on the owning part.
        std::string m_plane;         ///< Coordinate plane of reflection.
        double m_offset;             ///< Plane offset in model units.

        /// Define a symmetry plane for a control surface.
        ///
        /// @param[in] p_index Surface index on the part.
        /// @param[in] p_plane Coordinate plane.
        /// @param[in] p_offset Normal offset.
        CPGEOMirrorConstraint(std::size_t p_index, std::string p_plane, double p_offset);
    };
}
