#pragma once

#include <cstdint>
#include <vector>

namespace morphopt
{
    /// Local support of a uniform B-spline on one physical axis.
    struct BspBasis
    {
        int64_t m_first = 0;              ///< Index of the first control in the active span.
        std::vector<double> m_values;     ///< Basis values in ascending control order.
        std::vector<double> m_slopes;     ///< First derivatives in physical coordinates.
        std::vector<double> m_curvatures; ///< Second derivatives in physical coordinates.

        /// Evaluate a clamped or periodic span by the Cox-de Boor recurrence.
        ///
        /// @param[in] p_coordinate Physical sample coordinate.
        /// @param[in] p_low Lower domain limit.
        /// @param[in] p_high Upper domain limit.
        /// @param[in] p_count Number of independent controls.
        /// @param[in] p_degree Polynomial degree.
        /// @param[in] p_periodic Extend the knot grid past both ends and wrap the control indices.
        void evaluate(double p_coordinate, double p_low, double p_high, int64_t p_count, int p_degree,
                      bool p_periodic = false);
    };
}
