#include "shapeopt/objectivefuncs/shapederivative.h"
#include "codesign/constraints.h"
#include "codesign/update_offset_boundary_part.h"
#include "optcore/modelparams/materials/homogeneous_material.h"
#include "shapeopt/surfaces/grouped_basis.h"

#include <assembly/assembly.h>
#include <part/elements/dimension3/element_3d.h>
#include <torch/csrc/autograd/autograd.h>

namespace
{
    using namespace morphopt;
    using std::make_unique;

    /// Exercise a two-layer liner with a fixed external surface.
    ///
    /// @return Lined part with control meshes ready for tetrahedralization.
    std::shared_ptr<OffsetBoundaryPart> make_liner()
    {
        auto part = std::make_shared<OffsetBoundaryPart>("actuator", "surface_0_All", 1., 2, .05, 2);
        part->add_surface(CPGEOSurface::initialize_cylinder("surface_0", false, 4., 14., 1., {0., 0., 0.}, -1., false));
        part->add_surface(CPGEOSurface::initialize_cylinder("surface_1", true, 2., 10., .8, {0., 0., 2.}, -1., false));
        for (const auto &surface : part->m_surfaceinterfaces)
        {
            part->m_meshes.emplace_back(dynamic_cast<const CPGEOSurface &>(*surface), std::filesystem::path{});
        }
        return part;
    }

    /// Check extrusion distances, shared nodes, quadratic promotion and shell sensitivities.
    ///
    /// @param[in,out] p_part Geometry with initialized surface sampling.
    void check_mesh(OffsetBoundaryPart &p_part)
    {
        torchfea::AssemblyDefinition model;
        p_part.add_to_assembly(model);
        const auto &mesh = *model.get_parts().at("actuator");
        const auto &offset = mesh.get_node_sets().at("surface_1_offset");
        const auto &base = p_part.m_meshes[1].m_volume_ids;
        const auto &wedges = mesh.get_elements().at("C3D6")->m_elems;
        const auto &top = mesh.get_surfaces().at("surface_1_offset")->m_groups.at(0);
        if (offset.size() != base.size() || top.m_face != 1 || top.m_element_indices.size() * 2 != wedges.size() ||
            wedges.front()[3] != wedges[wedges.size() / 2][0])
        {
            throw std::runtime_error("Incorrect shell layer correspondence");
        }
        const auto rows = at::tensor(offset, at::kLong);
        const auto &nodes = mesh.m_parameters.m_nodes;
        const auto delta = nodes.index_select(0, rows) - nodes.index_select(0, at::tensor(base, at::kLong));
        if ((delta.norm(2, 1) - p_part.m_shell_thickness).abs().max().item<double>() > 1e-10)
        {
            throw std::runtime_error("Incorrect shell offset distance");
        }

        HomogeneousMaterial law("elastic", "actuator", MaterialModels::LinearElasticParams{1., .3}, 1.);
        law.set_materials(model);
        const auto assembly = model.create_component();
        assembly->initialize();
        assembly->prepare();
        const auto &shell =
            dynamic_cast<const torchfea::Element3D &>(assembly->get_part("actuator").get_element("C3D6"));
        if (shell.get_definition().get_type() != "C3D15" || !shell.get_weights().gt(0).all().item<bool>())
        {
            throw std::runtime_error("Invalid promoted shell wedges");
        }

        auto controls = p_part.obtain_design_sensitivity_vars().requires_grad_(true);
        const auto direction = at::sin(at::arange(controls.numel(), at::kDouble)).view_as(controls);
        const auto energy = [&](const Tensor &p_controls)
        {
            auto design = model;
            p_part.modify_assembly(p_controls, design);
            const auto &points = design.get_parts().at("actuator")->m_parameters.m_nodes;
            return points.index_select(0, rows).square().sum();
        };
        const auto gradient = torch::autograd::grad({energy(controls)}, {controls}).front();
        const auto analytic = (gradient * direction).sum();
        constexpr double h = 1e-5;
        const auto numerical =
            (energy(controls.detach() + h * direction) - energy(controls.detach() - h * direction)) / (2 * h);
        if (!at::allclose(analytic, numerical, 1e-5, 1e-6))
        {
            throw std::runtime_error("Incorrect shell coordinate derivative");
        }
    }

    /// Check the two active shell penalties against centered finite differences.
    ///
    /// @param[in] p_part Geometry with current volume correspondence.
    void check_constraints(const std::shared_ptr<OffsetBoundaryPart> &p_part)
    {
        UpdaterOffsetBoundaryPart update(p_part, 2, .1, make_unique<FixedUpdate>());
        update.add_objective(make_unique<ShapeDerivative>());
        auto radius = make_unique<InwardCurvatureRadius>();
        radius->m_margin = 3.;
        radius->m_barrier_thre_ratio = .6;
        radius->m_hard_violation_beta = 0.;
        update.add_constraint(std::move(radius));
        auto gap = make_unique<OffsetSurfaceMinThickness>();
        gap->m_min_distance = 4.2;
        gap->m_hard_violation_beta = 0.;
        update.add_constraint(std::move(gap));
        update.reinitialize("cpu", at::ones_like(p_part->obtain_design_sensitivity_vars()));
        const auto count = p_part->m_meshes[1].control_count();
        const auto grid = at::arange(count * 3, at::kDouble).view({count, 3});
        const auto direction = at::cos(.1 * grid);
        const auto origin = (.01 * at::sin(grid)).requires_grad_(true);
        const auto values = update.closure(origin);
        constexpr double h = 1e-5;
        const auto plus = update.closure(origin.detach() + h * direction);
        const auto minus = update.closure(origin.detach() - h * direction);
        for (std::size_t i = 1; i < values.size(); ++i)
        {
            const auto gradient = torch::autograd::grad({values[i]}, {origin}, {}, i + 1 < values.size()).front();
            const auto analytic = (gradient * direction).sum();
            const auto numerical = (plus[i] - minus[i]) / (2 * h);
            if (!at::allclose(analytic, numerical, 1e-4, 1e-6) || gradient.norm().item<double>() == 0)
            {
                throw std::runtime_error("Incorrect derivative for " + update.m_constraint_weights[i - 1].m_name);
            }
        }
    }
}

/// Test shell generation and its derivatives without running an optimization.
///
/// @return Zero on success.
int main()
{
    auto part = make_liner();
    check_mesh(*part);
    check_constraints(part);
    return 0;
}
