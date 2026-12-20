#include "shapeopt/boundary_part.h"
#include "shapeopt/surfaces/base_constraints.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/surfaces/shape_samples.h"

#include <torch/csrc/autograd/autograd.h>

#include <numbers>
#include <stdexcept>
#include <utility>

namespace
{
    using namespace morphopt;

    /// Check a quarter turn around X followed by the vector (3,-4,2).
    ///
    /// @param[in] p_source Original xyz rows.
    /// @param[in] p_target Transformed xyz rows.
    void check_pose(const at::Tensor &p_source, const at::Tensor &p_target)
    {
        const auto expected =
            at::stack({p_source.select(1, 0) + 3., -p_source.select(1, 2) - 4., p_source.select(1, 1) + 2.}, 1);
        if (!at::allclose(p_target, expected, 1e-10, 1e-10))
        {
            throw std::runtime_error("Follower lost the source pose");
        }
    }

    /// Verify both surface samples and the adjoint of the rigid copy operation.
    ///
    /// @param[in,out] p_part Source and follower on the same backend.
    void check_relation(BoundaryPart &p_part)
    {
        const SurfaceRelationConstraint relation(0, 1, {3., -4., 2., std::numbers::pi / 2., 0., 0.});
        p_part.add_relation(relation);
        p_part.reinitialize(fs::temp_directory_path(), 0);
        const auto &source =
            dynamic_cast<const ControlPointSurface &>(*p_part.m_surfaceinterfaces.at(relation.m_source));
        auto &target = dynamic_cast<ControlPointSurface &>(*p_part.m_surfaceinterfaces.at(relation.m_target));
        check_pose(source.control_points(), target.control_points());
        target.m_volume_ids = {42};
        p_part.reinitialize(fs::temp_directory_path(), 0);
        if (p_part.m_surfaceinterfaces.at(relation.m_target).get() != &target || !target.m_volume_ids.empty())
        {
            throw std::runtime_error("Follower refresh changed its registered surface or retained stale volume IDs");
        }
        check_pose(source.control_points(), target.control_points());
        if (source.m_faces != target.m_faces || source.m_nodes.size() != target.m_nodes.size())
        {
            throw std::runtime_error("Follower topology differs from its source");
        }
        check_pose(source.map_design_nodes(source.control_points()), target.map_design_nodes(target.control_points()));
        const auto controls = source.control_points().requires_grad_(true);
        const auto follower = relation.apply(controls);
        check_pose(controls, follower);
        const auto cost = controls.select(1, 0).sum() + follower.select(1, 1).sum();
        const auto gradient = torch::autograd::grad({cost}, {controls}).front();
        const auto expected = at::tensor({1., 0., -1.}, at::kDouble).expand_as(gradient);
        if (!at::allclose(gradient, expected, 1e-10, 1e-10))
        {
            throw std::runtime_error("Follower gradient did not reach the source");
        }
    }

    /// A copied rotational orbit must still commute with symmetry projection after tilting the axis.
    void check_cpgeo_copy()
    {
        auto source = CPGEOSurface::initialize_cylinder("surface_0", true, 4., 10., 1.5, {1., 2., 0.}, -1., true);
        source->add_constraint(CPGEORotationalSymmetryConstraint({0, 0, 1}, 3, {1., 2., 0.}));
        BoundaryPart part("body", "surface_0_All", 1., 1);
        part.add_surface(std::move(source));
        part.add_surface(CPGEOSurface::initialize_sphere("surface_1", false, 3., 1., {}));
        check_relation(part);
        const auto &follower = dynamic_cast<const CPGEOSurface &>(*part.m_surfaceinterfaces[1]);
        if (!follower.m_is_updatable || follower.m_init_size != 1.5 || !follower.m_initial.m_vertices.empty() ||
            !part.m_node_sets.contains("surface_1_Bottom") || !part.m_node_sets.contains("surface_1_Head"))
        {
            throw std::runtime_error("Follower retained its original geometry or lost the source end sets");
        }
        const auto &leader = dynamic_cast<const CPGEOSurface &>(*part.m_surfaceinterfaces[0]);
        const auto &caps = follower.m_disks;
        if (caps.size() != 2 || std::abs(caps[1][1] + 14.) > 1e-10 || std::abs(caps[1][2] - 4.) > 1e-10 ||
            caps[1][3] != leader.m_disks[1][3])
        {
            throw std::runtime_error("Incorrect transformed cap");
        }
        const auto zero = at::zeros_like(leader.control_points());
        const ShapeSamples first(part.m_surfaceinterfaces[0], zero, at::Device("cpu"), false);
        const ShapeSamples second(part.m_surfaceinterfaces[1], zero, at::Device("cpu"), false);
        const auto delta = at::tensor({.02, .03, -.04}, at::kDouble);
        const auto transformed = at::tensor({.02, .04, .03}, at::kDouble);
        check_pose(first.project(first.m_origin + delta), second.project(second.m_origin + transformed));
    }

    /// A structured follower adopts the source basis even if the original grids differ.
    void check_bsp_copy()
    {
        BoundaryPart part("body", "surface_0_All", 1., 1);
        part.add_surface(BspSurface::initialize_cylinder("surface_0", true, 2., 16., 1.));
        part.add_surface(BspSurface::initialize_cylinder("surface_1", true, 3., 18., 1.));
        check_relation(part);
        const auto &source = std::dynamic_pointer_cast<const BspSurface>(part.m_surfaceinterfaces[0]);
        const auto &target = std::dynamic_pointer_cast<const BspSurface>(part.m_surfaceinterfaces[1]);
        check_pose(source->m_initial_controls, target->m_initial_controls);
        if (target->m_rows != source->m_rows || target->m_columns != source->m_columns ||
            target->m_controls.is_alias_of(source->m_controls))
        {
            throw std::runtime_error("BSP follower has an invalid control net");
        }
    }
}

/// Exercise rigid relations for both supported surface families.
///
/// @return Zero on success.
int main()
{
    check_bsp_copy();
    check_cpgeo_copy();
}
