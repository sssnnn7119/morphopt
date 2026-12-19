#pragma once

#include "optcore/task.h"
#include "shapeopt/objectivefuncs/basefuncs.h"

#include <cstddef>
#include <vector>

namespace morphopt
{
    /// Pairwise surface clearance bounds.
    struct Distance : BaseConstraints
    {
        std::vector<std::vector<double>> m_min_distance; ///< Square matrix in surface order, in model units.

        /// Validate one clearance per ordered surface pair.
        ///
        /// @param[in] p_settings Distance parameters.
        /// @param[in] p_surface_count Number of surfaces on the part.
        Distance(const Json &p_settings, std::size_t p_surface_count);

        /// Bind candidate pairs, area weights and minimum gaps at the solved design.
        ///
        /// @param[in] p_blocks Frozen stencils in surface order.
        void initialize(const std::vector<ShapeSamples> &p_blocks);

        /// Release candidate buffers before the next FEA solve.
        void clear();

        /// Evaluate the Distance penalty in surface order.
        ///
        /// @param[in] p_values Current differentiable surface fields.
        /// @param[in] p_tolerance Transition relaxation.
        /// @param[in] p_probe Enable the calibration slope.
        /// @param[in] p_measure Collect peak violations.
        /// @return Unweighted integral.
        at::Tensor operator()(const GeometryValues &p_values, double p_tolerance, bool p_probe,
                              bool p_measure) override;

    private:
        at::Tensor m_first;    ///< First endpoint of each clearance pair.
        at::Tensor m_second;   ///< Second endpoint of each clearance pair.
        at::Tensor m_required; ///< Minimum distances in model units.
        at::Tensor m_areas;    ///< Area weights in point order.
    };
}
