#include "shapeopt/boundary_part.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/surfaces/mesh_surface.h"
#include "utils/tensor.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

#include <stdexcept>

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
    part.reinitialize(fs::temp_directory_path(), 0);

    const auto mesh = part.build_part();
    const auto original = to_aten(mesh.get_nodes());
    const auto &outer = *part.m_surfaceinterfaces[0];
    const auto &inner = *part.m_surfaceinterfaces[2];
    const auto controls = part.obtain_design_sensitivity_vars();
    if (!controls.equal(at::cat({outer.control_points(), inner.control_points()})))
    {
        throw std::runtime_error("Mixed surface controls are out of order");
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
    expected.index_add_(0, at::tensor(inner.m_volume_ids, at::kLong),
                        shift[1].expand({static_cast<int64_t>(inner.m_nodes.size()), 3}));
    if (!at::allclose(nodes, expected, 1e-10, 1e-10))
    {
        throw std::runtime_error("Design motion reached the wrong boundary nodes");
    }
    const auto gradient = torch::autograd::grad({nodes.sum()}, {shift}).front();
    const auto counts = at::tensor({double(outer.m_nodes.size()), double(inner.m_nodes.size())}, at::kDouble);
    if (!at::allclose(gradient, counts.view({2, 1}).expand_as(gradient), 1e-10, 1e-10))
    {
        throw std::runtime_error("Unexpected translation gradient for a mixed boundary");
    }
    part.reinitialize(fs::temp_directory_path(), 2);
    for (const auto &surface : part.m_surfaceinterfaces)
    {
        if (!surface->m_volume_ids.empty())
        {
            throw std::runtime_error("A refreshed surface still refers to the previous volume mesh");
        }
    }
}
