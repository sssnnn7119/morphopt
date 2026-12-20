#include "shapeopt/surfaces/base_constraints.h"

#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/control_mesh.h"

#include <utils/rotation.h>

namespace morphopt
{
    namespace
    {
        /// Transform xyz rows using the same affine operation for initialization and trial updates.
        ///
        /// @param[in] p_points Control points in source coordinates.
        /// @param[in] p_pose Rigid 3 by 4 transformation on the same device.
        /// @return Control points in follower coordinates.
        at::Tensor transform(const at::Tensor &p_points, const at::Tensor &p_pose)
        {
            return at::addmm(p_pose.select(1, 3), p_points, p_pose.narrow(1, 0, 3).t());
        }
    }

    SurfaceRelationConstraint::SurfaceRelationConstraint(std::size_t p_source, std::size_t p_target,
                                                         std::array<double, 6> p_pose)
        : m_source(p_source), m_target(p_target), m_pose(at::empty({3, 4}, at::kDouble))
    {
        detail::require(p_source != p_target, "A surface cannot follow itself");
        const auto pose = at::tensor(p_pose, at::kDouble);
        detail::require(pose.isfinite().all().item<bool>(), "Invalid surface relation pose");
        m_pose.narrow(1, 0, 3).copy_(torchfea::Rotation::from_rotvec(pose.slice(0, 3)).as_matrix());
        m_pose.select(1, 3).copy_(pose.slice(0, 0, 3));
    }

    void SurfaceRelationConstraint::apply(std::vector<at::Tensor> &p_controls) const
    {
        const auto &source = p_controls.at(m_source);
        if (!m_trial_pose.defined() || m_trial_pose.device() != source.device() ||
            m_trial_pose.scalar_type() != source.scalar_type())
        {
            m_trial_pose = m_pose.to(source.options());
        }
        p_controls.at(m_target) = transform(source, m_trial_pose);
    }

    void SurfaceRelationConstraint::reinitialize(std::vector<ControlMesh> &p_meshes) const
    {
        const auto &source = p_meshes.at(m_source);
        auto &target = p_meshes.at(m_target);
        detail::require((source.m_bsp && target.m_bsp) || (source.m_model && !target.m_bsp),
                        "Related surfaces must use the same control point model");
        target.m_volume_ids.clear();
        target.m_faces = source.m_faces;
        target.m_rebuilt = source.m_rebuilt;
        if (source.m_bsp)
        {
            // The follower keeps its registered identity. Immutable basis stencils can be shared.
            auto &surface = *target.m_bsp;
            surface.m_rows = source.m_bsp->m_rows;
            surface.m_columns = source.m_bsp->m_columns;
            surface.m_degree = source.m_bsp->m_degree;
            surface.m_init_size = source.m_bsp->m_init_size;
            surface.m_initial_controls = transform(source.m_bsp->m_initial_controls, m_pose);
            surface.m_controls = transform(source.m_bsp->m_controls, m_pose);
            target.m_indices = source.m_indices;
            target.m_weights = source.m_weights;
            target.sample_bsp();
            return;
        }

        // A physical symmetry S in source coordinates acts as P S P^-1 on the follower.
        // Reference knots and the indices of the symmetry orbits are unchanged.
        auto state = source.m_snapshot;
        auto &mesh = state.m_control_mesh;
        auto vertices = at::from_blob(mesh.m_vertices.data(), {int64_t(mesh.m_vertices.size()), 3}, at::kDouble);
        vertices.copy_(transform(vertices, m_pose));
        auto &group = state.m_options.m_constraints;
        const auto rotation = m_pose.narrow(1, 0, 3);
        if (!group.m_generators.empty())
        {
            const auto translation = m_pose.select(1, 3);
            auto conjugate = [&](std::vector<cpgeo::AffineTransform> &matrices)
            {
                auto rows = at::from_blob(matrices.data(), {int64_t(matrices.size()), 3, 4}, at::kDouble);
                auto linear = rows.narrow(2, 0, 3);
                auto offset = rows.select(2, 3);
                linear.copy_(rotation.matmul(linear).matmul(rotation.t()));
                offset.copy_(transform(offset, m_pose) - linear.matmul(translation));
            };
            conjugate(group.m_generators);
            conjugate(state.m_symmetry.m_transforms);
        }
        auto direction = at::from_blob(group.m_primary_direction.data(), {3}, at::kDouble);
        direction.copy_(rotation.mv(direction));
        target.m_model = std::make_unique<cpgeo::CPGEO>(std::move(mesh), state.m_options, std::move(state.m_symmetry),
                                                        std::move(state.m_reference_nodes));
        target.m_snapshot = target.m_model->snapshot();
        target.m_reference = source.m_reference;
        target.m_evaluated = target.m_model->evaluate_reference(target.m_snapshot.m_reference_nodes).m_positions;
        target.m_nodes = target.m_model->evaluate_reference(target.m_reference).m_positions;
        target.m_disks = source.m_disks;
        if (!target.m_disks.empty())
        {
            auto disks = at::from_blob(target.m_disks.front().data(), {static_cast<int64_t>(target.m_disks.size()), 4},
                                       at::kDouble);
            auto centers = disks.narrow(1, 0, 3);
            centers.copy_(transform(centers, m_pose));
        }
    }
}
