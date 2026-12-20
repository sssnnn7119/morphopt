#pragma once

#include <ATen/core/Tensor.h>
#include <array>
#include <cstddef>

namespace morphopt
{
    /// A follower receives the topology and rigidly transformed controls of a source surface.
    class SurfaceRelationConstraint
    {
    public:
        std::size_t m_source; ///< Source index in the boundary part.
        std::size_t m_target; ///< Follower index in the same part.

        /// Define a rigid relation between two distinct surfaces.
        ///
        /// @param[in] p_source Source surface index.
        /// @param[in] p_target Follower surface index.
        /// @param[in] p_pose Translation followed by an axis-angle rotation vector in radians.
        SurfaceRelationConstraint(std::size_t p_source, std::size_t p_target, std::array<double, 6> p_pose = {});

        /// Inspect the rigid map for transforming a follower's symmetry generators.
        ///
        /// @return CPU double affine matrix with three rows and four columns.
        [[nodiscard]] const at::Tensor &pose() const { return this->m_pose; }

        /// Transform the source trial into follower coordinates.
        ///
        /// @param[in] p_source Projected absolute control coordinates of the source.
        /// @return Differentiable follower controls on the source device.
        [[nodiscard]] at::Tensor apply(const at::Tensor &p_source) const;

    private:
        at::Tensor m_pose;               ///< Rigid 3 by 4 transform on the CPU.
        mutable at::Tensor m_trial_pose; ///< Cached transform on the current subproblem device.
    };
}
