#pragma once

#include <algorithm>

namespace morphopt
{
    /// Minimum admissible radius on the original cavity, including the offset allowance.
    constexpr double inward_radius(double thickness, double margin, double margin_ratio)
    {
        return thickness + std::max(thickness * margin_ratio + margin, 1e-12);
    }

    /// Default clearance between opposing regions of the offset cavity.
    constexpr double offset_clearance(double thickness)
    {
        return 2. * thickness;
    }
}
