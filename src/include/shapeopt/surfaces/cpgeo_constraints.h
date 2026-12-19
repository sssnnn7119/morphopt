#pragma once

#include "optcore/task.h"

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

        /// Resolve a CPGEO mirror against the declared surfaces.
        ///
        /// @param[in] p_mirror Mirror definition.
        /// @param[in] p_surface_count Number of surfaces in the part.
        CPGEOMirrorConstraint(const Json &p_mirror, std::size_t p_surface_count);
    };
}
