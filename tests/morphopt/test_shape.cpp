#include "optcore/task_parser.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/objectivefuncs/boundarys.h"
#include "shapeopt/update_boundary_part.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

#include <cmath>
#include <iostream>
#include <numeric>

/// Check the sparse pullback and all four subproblem terms against directional differences.
///
/// @param[in] p_argv Program and bending task.
/// @return Zero when the analytic and finite difference derivatives agree.
int main(int, char **p_argv)
{
    try
    {
        auto task = morphopt::TaskParser(p_argv[1]).parse();
        auto &part = dynamic_cast<morphopt::BoundaryPart &>(task.m_params->m_geometry->interface("actuator"));
        auto &update = dynamic_cast<morphopt::UpdaterBoundaryPart &>(*task.m_updater->m_updaters.at("actuator"));
        // Move the test envelope into the outer shell so its derivative is nonzero.
        dynamic_cast<morphopt::Cylinder &>(*update.m_constraints_funcs.at(2)).m_radius = 7.9;
        part.reinitialize(std::filesystem::temp_directory_path(), 0);
        int64_t count = 0;
        std::vector<at::Tensor> gradients;
        for (const auto &registered : part.m_surfaceinterfaces)
        {
            auto &surface = dynamic_cast<morphopt::CPGEOSurface &>(*registered);
            const auto rows = static_cast<int64_t>(surface.m_nodes.size());
            surface.m_volume_ids.resize(rows);
            std::iota(surface.m_volume_ids.begin(), surface.m_volume_ids.end(), int64_t{0});
            auto field = at::cos(0.15 * at::arange(rows * 3, at::kDouble)).reshape({rows, 3});
            count += surface.control_count();
            const auto map = surface.grouped_basis(surface.m_reference, false, at::Device("cpu"));
            auto controls = surface.control_points().requires_grad_(true);
            auto mapped = surface.map_design_nodes(controls);
            auto gradient = torch::autograd::grad({mapped}, {controls}, {field}).front();
            gradients.push_back(gradient);
            auto samples = map(controls).select(1, 0);
            auto value = (field * samples).sum();
            if (!at::allclose(samples, at::from_blob(surface.m_nodes.data(), {rows, 3}, at::kDouble), 1e-10, 1e-10) ||
                !at::allclose(value, (controls * gradient).sum(), 1e-10, 1e-10))
            {
                throw std::runtime_error("CPGEO evaluation or transpose mismatch");
            }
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
