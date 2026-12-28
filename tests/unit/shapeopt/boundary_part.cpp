#include "shapeopt/boundary_part.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/surfaces/mesh_surface.h"
#include "utils/tensor.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

#include <iterator>
#include <random>
#include <stdexcept>
#include <tuple>
#include <utility>

/// Check that a fixed triangular cavity takes no design rows between two different control nets.
///
/// @return Zero when the volume coordinates and both translation derivatives follow surface order.
int main()
{
    using namespace morphopt;
    BoundaryPart part("body", "surface_0_All", 2., 1);
    part.add_surface(CPGEOSurface::initialize_sphere("surface_0", true, 14., 3., {}));
    part.add_surface(std::make_unique<MeshSurface>(
        "surface_1", std::vector<Point>{{3., 0., 0.}, {5., 0., 0.}, {3., 2., 0.}, {3., 0., 2.}},
        std::vector<Face>{{0, 2, 1}, {0, 1, 3}, {1, 2, 3}, {0, 3, 2}}));
    part.add_surface(BspSurface::initialize_cylinder("surface_2", true, 2., 12., 1., 1, 1, 3, {-3., 0., -6.}));
    if (part.obtain_design_sensitivity_vars().defined())
    {
        throw std::runtime_error("Uninitialized surfaces supplied design variables");
    }
    const auto folder = fs::temp_directory_path() / ("morphopt-boundary-" + std::to_string(std::random_device{}()));
    part.reinitialize(folder, 1);
    if (!fs::is_regular_file(folder / "Surface-0_iter-0.cpgeo") ||
        !fs::is_regular_file(folder / "Surface-2_iter-0.npz") ||
        std::ranges::distance(fs::directory_iterator(folder)) != 2)
    {
        throw std::runtime_error("A mixed boundary must save each control net in its native format");
    }

    const auto mesh = part.build_part();
    const auto original = to_aten(mesh.get_nodes());
    auto &outer = *part.m_surfaceinterfaces[0];
    const auto &inner = *part.m_surfaceinterfaces[2];
    const auto controls = part.obtain_design_sensitivity_vars();
    if (!controls.equal(at::cat({outer.control_points(), inner.control_points()})))
    {
        throw std::runtime_error("Mixed surface controls are out of order");
    }

    // Only the BSP wall has matched UV coordinates. Both disks, including their rims, stay fixed.
    const auto ids = at::tensor(inner.m_volume_ids, at::kLong);
    const auto z = original.index_select(0, ids).select(1, 2);
    const auto wall = z.abs() < 6. - 1.e-5;
    const auto side = ids.masked_select(wall);
    for (const auto &[name, height] : {std::pair{"surface_2_Bottom", -6.}, std::pair{"surface_2_Head", 6.}})
    {
        const auto end = ids.masked_select((z - height).abs() < .001);
        const auto members = to_aten(mesh.get_node_set(name));
        if (!end.numel() || !std::get<0>(end.sort()).equal(std::get<0>(members.sort())))
        {
            throw std::runtime_error("BSP cap set lost its volume node correspondence");
        }
    }

    torchfea::api::AssemblyDefinition model;
    model.set_part(part.m_name, mesh);
    const auto shift = at::tensor({.1, .2, .3, -.2, .3, .1}, at::kDouble).view({2, 3}).requires_grad_(true);
    const auto trial = at::cat({outer.control_points() + shift[0], inner.control_points() + shift[1]});
    const auto moved = part.modify_assembly(trial, std::move(model));
    const auto nodes = to_aten(moved.get_part(part.m_name).get_nodes());
    auto expected = original.clone();
    expected.index_add_(0, at::tensor(outer.m_volume_ids, at::kLong),
                        shift[0].expand({static_cast<int64_t>(outer.m_nodes.size()), 3}));
    expected.index_add_(0, side, shift[1].expand({side.numel(), 3}));
    const auto caps = ids.masked_select(~wall);
    if (!at::allclose(nodes, expected, 1e-10, 1e-10) ||
        !nodes.index_select(0, caps).equal(original.index_select(0, caps)))
    {
        throw std::runtime_error("Design motion reached the wrong boundary nodes");
    }
    const auto gradient = torch::autograd::grad({nodes.sum()}, {shift}).front();
    const auto counts = at::tensor({double(outer.m_nodes.size()), double(side.numel())}, at::kDouble);
    if (!at::allclose(gradient, counts.view({2, 1}).expand_as(gradient), 1e-10, 1e-10))
    {
        throw std::runtime_error("Unexpected translation gradient for a mixed boundary");
    }
    part.reinitialize(folder, 2);
    fs::remove_all(folder);
    for (const auto &surface : part.m_surfaceinterfaces)
    {
        if (!surface->m_volume_ids.empty())
        {
            throw std::runtime_error("A refreshed surface still refers to the previous volume mesh");
        }
    }

    // Collapse a sampled edge while leaving the underlying CPGEO model intact.
    const auto face = outer.m_faces.front();
    outer.m_nodes[face[0]] = outer.m_nodes[face[1]];
    (void)part.build_part();
    if (!outer.m_rebuilt || outer.m_volume_ids.size() != outer.m_nodes.size())
    {
        throw std::runtime_error("Expected a reconstructed boundary with fresh volume node indices");
    }
}
