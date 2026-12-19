#pragma once

#include "shapeopt/objectivefuncs/basefuncs.h"

#include <cstddef>

namespace morphopt
{
    /// Signed volume term in the geometric constraint list of a CPGEO shape update.
    struct VolumeMaximization : BaseConstraints
    {
        std::size_t m_surf_idx; ///< Surface index in registration order.
        double m_weight;        ///< Coefficient multiplying the signed volume.

        /// Configure the selected boundary.
        ///
        /// @param[in] p_surf_idx Zero-based CPGEO surface index.
        /// @param[in] p_weight Scalar multiplier.
        explicit VolumeMaximization(std::size_t p_surf_idx, double p_weight = 1.)
            : m_surf_idx(p_surf_idx), m_weight(p_weight)
        {
            m_barrier.m_name = "VolumeMaximization";
        }

        /// Evaluate the volume enclosed by the oriented sample triangles.
        ///
        /// @param[in] p_values Differentiable surface positions and frozen connectivity.
        /// @param[in] p_tolerance Unused for a signed objective.
        /// @param[in] p_probe No barrier calibration is needed.
        /// @param[in] p_measure There is no peak violation to record.
        /// @return Negative weighted signed volume.
        at::Tensor operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe,
                              bool p_measure) override;
    };
}
