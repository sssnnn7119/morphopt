#pragma once

#include <string>
#include <tuple>

namespace at
{
    class Tensor;
}

namespace morphopt
{
    /// Polynomial barrier with an optional local surcharge beyond a peak limit.
    struct Barrier
    {
        std::string m_name; ///< Label for validation failures.
        double m_start = 1;
        double m_extra = 0;
        double m_peak = 0;

        /// Evaluate normalized violations, optionally collecting their maximum.
        ///
        /// @param[in] p_z Dimensionless transition coordinate.
        /// @param[in] p_probe Use the calibration slope floor.
        /// @param[in] p_measure Record peak violation.
        /// @param[in] p_exponent Polynomial degree used for the base and excess terms.
        /// @return Active sample indices and their penalties in the same order.
        std::tuple<at::Tensor, at::Tensor> penalty(const at::Tensor &p_z, bool p_probe, bool p_measure,
                                                   int p_exponent = 3);
    };
}
