#include "optcore/workspace.h"
#include "utils/tensor.h"

#include <ATen/ATen.h>
#include <torchfea.hpp>
#include <torch/csrc/autograd/autograd.h>

#include <cmath>
#include <stdexcept>

namespace
{
    using morphopt::Workspace;

    /// Compare an analytic result without relying on debug assertions.
    ///
    /// @param[in] p_actual Computed scalar.
    /// @param[in] p_expected Independent reference.
    void check(double p_actual, double p_expected)
    {
        if (!std::isfinite(p_actual) || std::abs(p_actual - p_expected) > 1e-10)
        {
            throw std::runtime_error("Workspace mismatch: " + std::to_string(p_actual) + " versus " +
                                     std::to_string(p_expected));
        }
    }

    /// An identity response must reproduce the box measure, including the rotation correction.
    ///
    /// @param[in] p_kind Coordinate selection and quadrature convention.
    /// @param[in] p_order Quadrature order.
    void check_box(Workspace::Kind p_kind, int p_order)
    {
        const int dimension = p_kind == Workspace::Kind::Plane ? 2 : 3;
        const int count = dimension == 2 ? 4 * p_order : 6 * p_order * p_order;
        std::vector<Workspace::Input> inputs;
        for (int d = 0; d < dimension; ++d)
        {
            inputs.push_back({d + 1., {{"load", d}}});
        }
        const Workspace workspace(p_kind, "tip", inputs, std::vector<std::string>(count), p_order);
        std::vector<double> points;
        for (const auto &sample : workspace.samples())
        {
            points.insert(points.end(), sample.m_point.begin(), sample.m_point.begin() + dimension);
        }
        const auto coordinates = at::tensor(points, at::kDouble).view({count, dimension});
        const auto identity = at::eye(dimension, at::kDouble).expand({count, dimension, dimension});
        auto motion_scale = at::scalar_tensor(1., at::kDouble).requires_grad_(true);
        auto jacobian_scale = at::scalar_tensor(1., at::kDouble).requires_grad_(true);
        const auto measure = workspace.measure(coordinates * motion_scale, identity * jacobian_scale);
        // The divergence of the cubic rotation flux is 3 - |r|^2/4.
        const double expected = p_kind == Workspace::Kind::Rotation ? 6. * (3. - 14. / 12.) / 24.
                                : dimension == 2                    ? 2.
                                                                    : 6.;
        check(measure.item<double>(), expected);
        const auto gradients = torch::autograd::grad({measure}, {motion_scale, jacobian_scale});
        if (p_kind != Workspace::Kind::Rotation)
        {
            check(gradients[0].item<double>(), expected);
        }
        check(gradients[1].item<double>(), (dimension - 1) * expected);
    }

    /// Exercise fixed-DOF restoration, grouped load columns and the archived pose case order.
    void check_pose()
    {
        std::vector<std::string> steps;
        for (int i = 0; i < 24; ++i)
        {
            steps.push_back("case_" + std::to_string(i + 1));
        }
        const std::vector<Workspace::Input> inputs{
            {0.06, {{"x1", 1}, {"x2", 1}}}, {0.06, {{"z", 1}}}, {0.06, {{"ry", 1}}}};
        const Workspace workspace(Workspace::Kind::Pose, "tip", inputs, steps, 2);
        check(workspace.samples().at(0).m_point[0], 0.);
        check(workspace.samples().at(0).m_point[1], 0.01267949192431123);
        check(workspace.samples().at(9).m_point[0], 0.04732050807568877);
        check(workspace.samples().at(9).m_point[1], 0.);
        check(workspace.samples().at(9).m_point[2], 0.01267949192431123);
        check(workspace.samples().at(23).m_point[2], 0.06);

        using namespace torchfea::api;
        const Tensor origin({0., 0., 0.}, {3});
        const std::int64_t fixed[] = {1, 3, 5};
        AssemblyDefinition model;
        model.set_reference_point("tip", ReferencePointDefinition(origin));
        model.set_boundary("guide", BoundaryDefinition::boundary_condition_rp("tip", fixed));
        model.set_load("x1", LoadDefinition::penalty_dof("tip", 0, "rp"));
        model.set_load("x2", LoadDefinition::penalty_dof("tip", 0, "rp"));
        model.set_load("z", LoadDefinition::penalty_dof("tip", 2, "rp"));
        model.set_load("ry", LoadDefinition::penalty_dof("tip", 4, "rp"));

        // Two parallel springs prescribe X. Their target derivatives are 0.4 and 0.6.
        FEAController controller(model);
        auto solver = controller.get_solver();
        for (std::size_t i = 0; i < steps.size(); ++i)
        {
            const auto &[x, z, ry] = workspace.samples()[i].m_point;
            WorkCondition step(steps[i]);
            step.set_load_parameters("x1", LoadParameters::penalty_dof(Tensor::scalar(.4), Tensor::scalar(x)));
            step.set_load_parameters("x2", LoadParameters::penalty_dof(Tensor::scalar(.6), Tensor::scalar(x)));
            step.set_load_parameters("z", LoadParameters::penalty_dof(Tensor::scalar(1.), Tensor::scalar(z)));
            step.set_load_parameters("ry", LoadParameters::penalty_dof(Tensor::scalar(1.), Tensor::scalar(ry)));
            solver.add_step(step);
        }
        controller.initialize();
        controller.solve();
        StaticSensitivityAnalyzer analyzer(controller.get_definition());
        for (const auto &step : steps)
        {
            analyzer.add_result(solver.get_result(step));
        }

        const Workspace translations(Workspace::Kind::Space, "tip", inputs, steps, 2);
        const auto bind = [](AssemblyDefinition &p_model, const Tensor &p_leaf)
        { p_model.set_reference_point("tip", ReferencePointDefinition(p_leaf)); };
        const auto objective = [&](std::span<const StaticSensitivityState> p_states)
        {
            morphopt::ObjectiveFunction::States states;
            for (std::size_t i = 0; i < steps.size(); ++i)
            {
                states.emplace(steps[i], p_states[i]);
            }
            // Y is fixed, so translation volume vanishes while the X-Z-Ry pose spans the box.
            check(translations(states).item<double>(), 0.);
            const auto pose = workspace(states);
            check(pose.item<double>(), 0.06 * 0.06 * 0.06);
            return morphopt::to_torchfea(pose);
        };
        const auto gradient =
            analyzer.get_jacobian_sensitivity(steps, {"x1", "x2", "z", "ry"}, origin, bind, objective);
        // Penalty coordinates are relative to the reference point's initial position.
        for (const auto value : gradient.copy_to_cpu())
        {
            check(value, 0.);
        }
    }
}

/// Verify planar, positional, pose and rotation quadrature and gradients.
///
/// @return Zero if each analytic check passes.
int main()
{
    for (const int order : {2, 3, 8})
    {
        for (const auto kind :
             {Workspace::Kind::Plane, Workspace::Kind::Space, Workspace::Kind::Rotation, Workspace::Kind::Pose})
        {
            check_box(kind, order);
        }
    }
    check_pose();
}
