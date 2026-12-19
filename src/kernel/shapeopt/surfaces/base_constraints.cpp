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
        /// @param[in] p_pose Homogeneous rigid transformation on the same device.
        /// @return Control points in follower coordinates.
        at::Tensor transform(const at::Tensor &p_points, const at::Tensor &p_pose)
        {
            const auto affine = p_pose.narrow(0, 0, 3);
            return at::addmm(affine.select(1, 3), p_points, affine.narrow(1, 0, 3).t());
        }
    }

    SurfaceRelationConstraint::SurfaceRelationConstraint(std::size_t p_source, std::size_t p_target,
                                                         std::array<double, 6> p_pose)
        : m_source(p_source), m_target(p_target), m_pose(at::eye(4, at::kDouble))
    {
        detail::require(p_source != p_target, "A surface cannot follow itself");
        const auto pose = at::tensor(p_pose, at::kDouble);
        detail::require(pose.isfinite().all().item<bool>(), "Invalid surface relation pose");
        auto affine = m_pose.narrow(0, 0, 3);
        affine.narrow(1, 0, 3).copy_(torchfea::Rotation::from_rotvec(pose.slice(0, 3)).as_matrix());
        affine.select(1, 3).copy_(pose.slice(0, 0, 3));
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
        detail::require((source.m_bsp && target.m_bsp) || (source.m_model && target.m_model),
                        "Related surfaces must use the same control point model");
        target.m_volume_ids.clear();
        target.m_faces = source.m_faces;
        target.m_rebuilt = source.m_rebuilt;
        const auto controls = transform(source.control_points(), m_pose);
        if (source.m_bsp)
        {
            // The follower keeps its registered identity. Immutable basis stencils can be shared.
            auto &surface = *target.m_bsp;
            surface.m_rows = source.m_bsp->m_rows;
            surface.m_columns = source.m_bsp->m_columns;
            surface.m_degree = source.m_bsp->m_degree;
            surface.m_init_size = source.m_bsp->m_init_size;
            surface.m_initial_controls = transform(source.m_bsp->m_initial_controls, m_pose);
            surface.m_controls = controls;
            target.m_indices = source.m_indices;
            target.m_weights = source.m_weights;
            target.sample_bsp();
            return;
        }

        // A physical symmetry S in source coordinates acts as P S P^-1 on the follower.
        // Reference knots and the indices of the symmetry orbits are unchanged.
        const auto &state = *source.m_snapshot;
        auto mesh = state.m_control_mesh;
        mesh.m_vertices = controls.data_ptr<double>();
        auto options = state.m_options;
        auto group = *options.m_constraints;
        auto map = state.m_symmetry;
        options.m_constraints = &group;
        options.m_restored_map = nullptr;
        const auto rotation = m_pose.narrow(0, 0, 3).narrow(1, 0, 3);
        at::Tensor generators, transforms;
        if (group.m_generator_count)
        {
            // CPGEO requires the last row to be exactly [0, 0, 0, 1].
            auto inverse = at::eye(4, m_pose.options());
            auto affine = inverse.narrow(0, 0, 3);
            affine.narrow(1, 0, 3).copy_(rotation.t());
            affine.select(1, 3).copy_(-rotation.t().mv(m_pose.select(1, 3).slice(0, 0, 3)));
            auto conjugate = [&](const double *p_data, std::size_t p_count)
            {
                auto matrices =
                    at::from_blob(const_cast<double *>(p_data), {static_cast<int64_t>(p_count), 4, 4}, at::kDouble);
                return m_pose.matmul(matrices).matmul(inverse).contiguous();
            };
            generators = conjugate(group.m_generators, group.m_generator_count);
            transforms = conjugate(map.m_transforms, map.m_transform_count);
            group.m_generators = generators.data_ptr<double>();
            map.m_transforms = transforms.data_ptr<double>();
            options.m_restored_map = &map;
        }
        auto direction = at::from_blob(group.m_primary_direction, {3}, at::kDouble);
        direction.copy_(rotation.mv(direction));
        cpgeo_surface *model = nullptr;
        check_cpgeo(cpgeo_surface_create_with_reference(&mesh, &options, state.m_reference_nodes, &model),
                    "copy related surface");
        target.m_model.reset(model);
        const cpgeo_snapshot *snapshot = nullptr;
        check_cpgeo(cpgeo_snapshot_create(model, &snapshot), "snapshot related surface");
        target.m_snapshot.reset(snapshot);
        target.m_reference = source.m_reference;
        target.m_evaluated = target.evaluate(state.m_reference_nodes, mesh.m_vertex_count);
        target.m_nodes = target.evaluate(target.m_reference.front().data(), target.m_reference.size());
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
