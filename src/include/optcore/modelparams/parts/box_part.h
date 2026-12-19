#pragma once

#include "optcore/modelparams/parts/fixed_part.h"

namespace morphopt
{
    /// Structured C3D8 box with six named surfaces and their boundary nodes.
    class BoxPart : public FixedPart
    {
    public:
        /// Generate at least two hexahedra per axis in XYZ order.
        ///
        /// @param[in] p_name Part registration name.
        /// @param[in] p_exterior Exterior surface, defaulting to extern.
        /// @param[in] p_length X extent in model units.
        /// @param[in] p_height Y extent in model units.
        /// @param[in] p_depth Z extent in model units.
        /// @param[in] p_mesh_size Target cell size.
        /// @param[in] p_order Interpolation order, one or two.
        /// @param[in] p_instances Assembly placements, defaulting to the identity.
        BoxPart(std::string p_name, std::string p_exterior, double p_length, double p_height, double p_depth,
                double p_mesh_size, int p_order, std::vector<Instance> p_instances = {});
    };
}
