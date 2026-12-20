#pragma once

#include <ATen/core/Tensor.h>
#include <array>
#include <cstddef>
#include <vector>

namespace morphopt
{
    struct ControlMesh;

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

        /// Refresh the follower after reconstruction and before volume meshing.
        ///
        /// @param[in,out] p_meshes Initialized meshes in surface registration order.
        void reinitialize(std::vector<ControlMesh> &p_meshes) const;

        /// Replace the follower trial with a differentiable transform of its source.
        ///
        /// @param[in,out] p_controls Projected absolute control coordinates by surface.
        void apply(std::vector<at::Tensor> &p_controls) const;

    private:
        at::Tensor m_pose;               ///< Rigid 3 by 4 transform on the CPU.
        mutable at::Tensor m_trial_pose; ///< Cached transform on the current subproblem device.
    };
}
