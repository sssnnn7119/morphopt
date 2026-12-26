#pragma once

#include "shapeopt/objectivefuncs/basefuncs.h"

#include <cstddef>
#include <functional>
#include <vector>

namespace morphopt
{
    /// Pairwise surface clearance bounds.
    struct Distance : BaseConstraints
    {
        std::vector<std::vector<double>> m_min_distance; ///< Square matrix in surface order, in model units.

        /// Define one clearance per ordered surface pair.
        ///
        /// @param[in] p_distances Square matrix in surface order.
        explicit Distance(std::vector<std::vector<double>> p_distances);

        /// Require one row and column for every registered boundary.
        void validate(const BoundaryPart &p_part) const override;

        /// Enumerate close sample pairs in deterministic row order.
        ///
        /// @param[in] p_points Cartesian reference points.
        /// @param[in] p_radius Search radius in model units.
        /// @param[in] p_visit Function receiving two indices and their squared distance.
        static void for_each_pair(const at::Tensor &p_points, double p_radius,
                                  const std::function<void(int64_t, int64_t, double)> &p_visit);

        /// Bind candidate pairs, area weights and minimum gaps at the solved design.
        ///
        /// @param[in] p_blocks Frozen stencils in surface order.
        /// @param[in] p_part Geometry evaluated by this updater.
        void initialize(const std::vector<ShapeSamples> &p_blocks, const BoundaryPart &p_part) override;

        /// Release candidate buffers before the next FEA solve.
        void clear() override;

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
