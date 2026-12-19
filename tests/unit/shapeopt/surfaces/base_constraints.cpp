#include "shapeopt/surfaces/base_constraints.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/grouped_basis.h"

#include <torch/csrc/autograd/autograd.h>

#include <numbers>
#include <stdexcept>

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
    /// @param[in,out] p_meshes Source and follower on the same backend.
    void check_relation(std::vector<ControlMesh> &p_meshes)
    {
        const SurfaceRelationConstraint relation(0, 1, {3., -4., 2., std::numbers::pi / 2., 0., 0.});
        relation.reinitialize(p_meshes);
        auto &source = p_meshes[0];
        auto &target = p_meshes[1];
        check_pose(source.control_points(), target.control_points());
        if (source.m_faces != target.m_faces || source.m_nodes.size() != target.m_nodes.size())
        {
            throw std::runtime_error("Follower topology differs from its source");
        }
        check_pose(source.map_design_nodes(source.control_points()), target.map_design_nodes(target.control_points()));
        const auto controls = source.control_points().requires_grad_(true);
        std::vector<at::Tensor> trial{controls, target.control_points()};
        relation.apply(trial);
        const auto cost = trial[0].select(1, 0).sum() + trial[1].select(1, 1).sum();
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
        CPGEOSurface source("surface_0", true, 4., 10., 1.5, {1., 2., 0.}, -1., true);
        source.m_generators.push_back(CPGEORotationalSymmetryConstraint(0, {0, 0, 1}, 3, {1., 2., 0.}).m_transform);
        CPGEOSurface target("surface_1", true, 3., 6., 1.5, {}, -1., false);
        std::vector<ControlMesh> meshes;
        meshes.emplace_back(source, fs::path{});
        meshes.emplace_back(target, fs::path{});
        check_relation(meshes);
        const auto &caps = meshes[1].m_disks;
        if (caps.size() != 2 || std::abs(caps[1][1] + 14.) > 1e-10 || std::abs(caps[1][2] - 4.) > 1e-10 ||
            caps[1][3] != meshes[0].m_disks[1][3])
        {
            throw std::runtime_error("Incorrect transformed cap");
        }
        const auto zero = at::zeros_like(meshes[0].control_points());
        const ShapeSamples first(meshes[0], zero, at::Device("cpu"), true, false);
        const ShapeSamples second(meshes[1], zero, at::Device("cpu"), true, false);
        const auto delta = at::tensor({.02, .03, -.04}, at::kDouble);
        const auto transformed = at::tensor({.02, .04, .03}, at::kDouble);
        check_pose(first.project(first.m_origin + delta), second.project(second.m_origin + transformed));
    }

    /// A structured follower adopts the source basis even if the original grids differ.
    void check_bsp_copy()
    {
        auto source = std::make_shared<BspSurface>("surface_0");
        auto target = std::make_shared<BspSurface>("surface_1");
        source->initialize_cylinder(2., 16., 1.);
        target->initialize_cylinder(3., 18., 1.);
        std::vector<ControlMesh> meshes;
        meshes.emplace_back(source, fs::path{});
        meshes.emplace_back(target, fs::path{});
        check_relation(meshes);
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
