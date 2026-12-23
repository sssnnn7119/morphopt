#include "codesign/constraints.h"
#include "codesign/update_offset_boundary_part.h"
#include "optcore/modelparams/materials/homogeneous_material.h"
#include "shapeopt/objectivefuncs/shapederivative.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/surfaces/shape_samples.h"
#include "utils/tensor.h"

#include <ATen/ATen.h>
#include <cmath>
#include <torch/csrc/autograd/autograd.h>

namespace
{
    using namespace morphopt;
    using std::make_unique;

    /// Exercise a two-layer liner with a fixed external surface.
    ///
    /// @param[in] p_thickness Total thickness across both layers.
    /// @return Lined part with control meshes ready for tetrahedralization.
    std::shared_ptr<OffsetBoundaryPart> make_liner(double p_thickness = .05)
    {
        auto part = std::make_shared<OffsetBoundaryPart>("actuator", "surface_0_All", 1., 2, p_thickness, 2);
        part->add_surface(CPGEOSurface::initialize_cylinder("surface_0", false, 4., 14., 1., {0., 0., 0.}, -1., false));
        part->add_surface(CPGEOSurface::initialize_cylinder("surface_1", true, 2., 10., .8, {0., 0., 2.}, -1., false));
        part->reinitialize(std::filesystem::temp_directory_path(), 0);
        return part;
    }

    /// Check extrusion distances, shared nodes, quadratic promotion and shell sensitivities.
    ///
    /// @param[in,out] p_part Geometry with initialized surface sampling.
    void check_mesh(OffsetBoundaryPart &p_part)
    {
        const auto mesh = p_part.build_part();
        const auto rows = to_aten(mesh.get_node_set("surface_1_offset"));
        const auto &base = p_part.m_surfaceinterfaces[1]->m_volume_ids;
        const auto wedges = to_aten(mesh.get_element("C3D6").get_connectivity());
        const auto top = mesh.get_surface("surface_1_offset");
        if (rows.numel() != static_cast<int64_t>(base.size()) || top.get_face(0) != 1 ||
            top.get_indices(0).numel() * 2 != static_cast<std::size_t>(wedges.size(0)) ||
            wedges[0][3].item<int64_t>() != wedges[wedges.size(0) / 2][0].item<int64_t>())
        {
            throw std::runtime_error("Incorrect shell layer correspondence");
        }
        const auto nodes = to_aten(mesh.get_nodes());
        const auto delta = nodes.index_select(0, rows) - nodes.index_select(0, at::tensor(base, at::kLong));
        if ((delta.norm(2, 1) - p_part.m_shell_thickness).abs().max().item<double>() > 1e-10)
        {
            throw std::runtime_error("Incorrect shell offset distance");
        }

        HomogeneousMaterial law("elastic", "actuator", MaterialModels::LinearElasticParams{1., .3}, 1.);
        torchfea::api::AssemblyDefinition model;
        model.set_part(p_part.m_name, mesh);
        model.set_instance(p_part.m_name, torchfea::api::InstanceDefinition(p_part.m_name));
        model = law.set_materials(std::move(model));
        torchfea::api::FEAController controller(model);
        controller.initialize();
        auto assembly = controller.get_assembly();
        assembly.prepare();
        const auto shell = assembly.get_part("actuator").get_element("C3D6");
        if (shell.get_definition().get_type() != "C3D15" || !to_aten(shell.get_weights()).gt(0).all().item<bool>())
        {
            throw std::runtime_error("Invalid promoted shell wedges");
        }

        // Each wedge must follow TorchFEA's oriented corner nodes even after C3D4 promotion.
        const auto core = assembly.get_part("actuator").get_element("C3D4");
        const auto tets = to_aten(mesh.get_element("C3D4").get_connectivity());
        const auto cavity = mesh.get_surface("surface_1_All");
        int64_t first = 0;
        for (std::size_t i = 0; i < cavity.get_group_count(); ++i)
        {
            const auto corners = to_aten(core.get_surface_nodes(cavity.get_face(i))).narrow(0, 0, 3);
            const auto faces = tets.index_select(0, to_aten(cavity.get_indices(i))).index_select(1, corners);
            if (!wedges.narrow(0, first, faces.size(0)).narrow(1, 0, 3).equal(faces))
            {
                throw std::runtime_error("Wedge winding differs from the TorchFEA cavity");
            }
            first += faces.size(0);
        }

        auto controls = p_part.obtain_design_sensitivity_vars().requires_grad_(true);
        const auto direction = at::sin(at::arange(controls.numel(), at::kDouble)).view_as(controls);
        const auto energy = [&](const Tensor &p_controls)
        {
            const auto design = p_part.modify_assembly(p_controls, model.clone());
            const auto points = to_aten(design.get_part("actuator").get_nodes());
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

    /// Compare automatic limits at t = 1.2 with explicit values on a narrow cavity.
    void check_default_limits()
    {
        const auto part = make_liner(1.2);
        UpdaterOffsetBoundaryPart update(part, 2, .1, make_unique<FixedUpdate>());
        update.add_objective(make_unique<ShapeDerivative>());
        update.add_constraint(make_unique<InwardCurvatureRadius>());
        update.add_constraint(make_unique<OffsetSurfaceMinThickness>());

        auto radius = make_unique<InwardCurvatureRadius>();
        radius->m_margin_ratio = 0.;
        radius->m_margin = .94; // 0.4 + 0.45 * 1.2
        update.add_constraint(std::move(radius));
        auto gap = make_unique<OffsetSurfaceMinThickness>();
        gap->m_min_distance = 2.4;
        update.add_constraint(std::move(gap));

        const auto controls = part->obtain_design_sensitivity_vars();
        update.reinitialize("cpu", at::ones_like(controls));
        const auto values = update.closure(at::zeros_like(controls));
        for (int i : {1, 2})
        {
            const double loss = values[i].item<double>();
            if (!std::isfinite(loss) || loss <= 0 || !at::allclose(values[i], values[i + 2], 1e-9, 0.))
            {
                throw std::runtime_error("Incorrect thickness-based limit for " +
                                         update.m_constraint_weights[i - 1].m_name);
            }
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
        const auto count = p_part->m_surfaceinterfaces[1]->control_count();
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
    check_default_limits();
    return 0;
}
