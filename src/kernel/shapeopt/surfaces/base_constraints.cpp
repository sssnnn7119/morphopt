#include "shapeopt/surfaces/base_constraints.h"

#include "utils/validation.h"

#include <ATen/ATen.h>

namespace morphopt
{
    SurfaceRelationConstraint::SurfaceRelationConstraint(std::size_t p_source, std::size_t p_target,
                                                         std::array<double, 6> p_pose)
        : m_source(p_source), m_target(p_target), m_pose(at::empty({3, 4}, at::kDouble))
    {
        detail::require(p_source != p_target, "A surface cannot follow itself");
        const auto pose = at::tensor(p_pose, at::kDouble);
        detail::require(pose.isfinite().all().item<bool>(), "Invalid surface relation pose");
        // Exponentiate the skew matrix of the axis-angle vector, including zero rotation.
        const auto x = p_pose[3], y = p_pose[4], z = p_pose[5];
        const auto skew = at::tensor({0., -z, y, z, 0., -x, -y, x, 0.}, at::kDouble).view({3, 3});
        m_pose.narrow(1, 0, 3).copy_(at::linalg_matrix_exp(skew));
        m_pose.select(1, 3).copy_(pose.slice(0, 0, 3));
    }

    at::Tensor SurfaceRelationConstraint::apply(const at::Tensor &p_source) const
    {
        if (!m_trial_pose.defined() || m_trial_pose.device() != p_source.device() ||
            m_trial_pose.scalar_type() != p_source.scalar_type())
        {
            m_trial_pose = m_pose.to(p_source.options());
        }
        return at::addmm(this->m_trial_pose.select(1, 3), p_source, this->m_trial_pose.narrow(1, 0, 3).t());
    }
}
