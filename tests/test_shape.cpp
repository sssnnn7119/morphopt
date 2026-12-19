#include "opt_runner.h"
#include "shapeopt/surfaces/grouped_basis.h"
#include "shapeopt/update_boundary_part.h"
#include "shapeopt/objectivefuncs/boundarys.h"

#include <torch/csrc/autograd/autograd.h>

#include <cmath>
#include <iostream>
#include <numeric>

namespace
{
    /// Check the transpose identity with dense, partially active and zero quadrature gradients.
    ///
    /// @param[in] p_block Frozen derivative stencils and control coordinates.
    void check_transpose(const morphopt::ShapeSamples &p_block)
    {
        auto x = p_block.m_origin.detach().requires_grad_(true);
        auto samples = (*p_block.m_derivatives)(x);
        auto field = at::sin(at::arange(samples.numel(), samples.options())).view_as(samples);
        for (int pass = 0; pass < 3; ++pass)
        {
            auto gradient = torch::autograd::grad({samples}, {x}, {field}, pass != 2).front();
            if (!at::allclose((x * gradient).sum(), (samples * field).sum(), 1e-10, 1e-9))
            {
                throw std::runtime_error("Derivative stencil transpose mismatch");
            }
            if (pass < 2)
            {
                field.slice(0, pass, samples.size(0), 2).zero_();
            }
        }
    }
}

/// Check the sparse pullback and all four subproblem terms against directional differences.
///
/// @param[in] p_argv Program and bending task.
/// @return Zero when the analytic and finite difference derivatives agree.
int main(int, char **p_argv)
{
    try
    {
        auto task = morphopt::load_task(p_argv[1]);
        auto &part = dynamic_cast<morphopt::BoundaryPart &>(task.m_params.m_geometry.interface("actuator"));
        auto &update = dynamic_cast<morphopt::UpdaterBoundaryPart &>(*task.m_updater.m_geometry.at("actuator"));
        // Move the test envelope into the outer shell so its derivative is nonzero.
        dynamic_cast<morphopt::Cylinder &>(*update.m_constraints_funcs.at(2)).m_radius = 7.9;
        auto &meshes = part.m_meshes;
        long count = 0;
        std::vector<at::Tensor> gradients;
        for (const auto &surface : part.m_surfaceinterfaces)
        {
            auto spec = dynamic_cast<const morphopt::CPGEOSurface &>(*surface);
            spec.m_seed_size = 2;
            auto &mesh = meshes.emplace_back(spec, std::filesystem::path{});
            const auto rows = static_cast<int64_t>(mesh.m_nodes.size());
            mesh.m_volume_ids.resize(rows);
            std::iota(mesh.m_volume_ids.begin(), mesh.m_volume_ids.end(), 0L);
            auto field = at::cos(0.15 * at::arange(rows * 3, at::kDouble)).reshape({rows, 3});
            count += mesh.m_snapshot->m_control_mesh.m_vertex_count;
            morphopt::GroupedBasis map(*mesh.basis(mesh.m_reference, CPGEO_BASIS_FIRST), false, at::Device("cpu"));
            const auto &net = mesh.m_snapshot->m_control_mesh;
            auto controls = at::from_blob(const_cast<double *>(net.m_vertices),
                                          {static_cast<int64_t>(net.m_vertex_count), 3}, at::kDouble);
            controls.requires_grad_(true);
            auto mapped = mesh.map_design_nodes(controls);
            auto gradient = torch::autograd::grad({mapped}, {controls}, {field}).front();
            gradients.push_back(gradient);
            auto samples = map(controls).select(1, 2);
            auto value = (field * samples).sum();
            if (!at::allclose(samples, at::from_blob(mesh.m_nodes.data(), {rows, 3}, at::kDouble), 1e-10, 1e-10) ||
                !at::allclose(value, (controls * gradient).sum(), 1e-10, 1e-10))
            {
                throw std::runtime_error("CPGEO evaluation or transpose mismatch");
            }
        }
        for (size_t i = 0; i < meshes.size(); ++i)
        {
            morphopt::ShapeSamples block(meshes[i], gradients[i], at::Device("cpu"), true, true);
            check_transpose(block);
        }
        update.reinitialize("cpu", at::cat(gradients));
        update.m_tolerance = 0.05;
        auto grid = at::arange(count * 3, at::kDouble).view({count, 3});
        auto direction = at::sin(grid * 0.25);
        auto origin = (at::cos(grid) * 0.1).requires_grad_(true);
        auto terms = update.closure(origin);
        constexpr double epsilon = 1e-5;
        auto plus = update.closure(origin.detach() + epsilon * direction);
        auto minus = update.closure(origin.detach() - epsilon * direction);
        for (std::size_t i = 0; i < terms.size(); ++i)
        {
            auto gradient = torch::autograd::grad({terms[i]}, {origin}, {}, i + 1 < terms.size()).front();
            auto projected = (gradient * direction).sum();
            auto difference = (plus[i] - minus[i]) / (2 * epsilon);
            std::cout << (i ? update.m_constraint_weights[i - 1].m_name : "ShapeDerivative") << " "
                      << projected.item<double>() << " vs " << difference.item<double>() << '\n';
            if (!at::allclose(projected, difference, 1e-4, 1e-7) || gradient.norm().item<double>() == 0)
            {
                throw std::runtime_error("Shape derivative mismatch");
            }
        }
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
