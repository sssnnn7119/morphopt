#include "optcore/workspace.h"

#include <assembly/boundarys/boundary_condition_rp.h>
#include <assembly/loads/concentrate_force.h>
#include <assembly/loads/moment.h>
#include <assembly/reference_point.h>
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
        const Workspace workspace(
            Workspace::Kind::Pose, "tip",
            {{0.06, {{"force", 0}, {"extra", 0}}}, {0.06, {{"force", 1}}}, {0.06, {{"force", 2}}}}, steps, 2);
        check(workspace.samples().at(0).m_point[0], 0.);
        check(workspace.samples().at(0).m_point[1], 0.01267949192431123);
        check(workspace.samples().at(9).m_point[0], 0.04732050807568877);
        check(workspace.samples().at(9).m_point[1], 0.);
        check(workspace.samples().at(9).m_point[2], 0.01267949192431123);
        check(workspace.samples().at(23).m_point[2], 0.06);

        torchfea::AssemblyDefinition model;
        model.add_reference_point(
            torchfea::ReferencePointDefinition(torchfea::ReferencePointParameters(at::zeros({3}, at::kDouble))), "tip");
        model.add_boundary(torchfea::BoundaryConditionRpDefinition("tip", {1, 3, 5}), "guide");
        model.add_load(torchfea::ConcentrateForceDefinition("tip"), "force");
        model.add_load(torchfea::MomentDefinition("tip"), "extra");
        auto assembly = model.create_component();
        assembly->initialize();
        assembly->prepare();
        std::vector<torchfea::StaticResult> solved(steps.size());
        morphopt::ObjectiveFunction::States states;
        for (std::size_t i = 0; i < steps.size(); ++i)
        {
            auto &result = solved[i];
            result.m_gc = at::tensor(workspace.samples()[i].m_point, at::kDouble);
            result.m_work_condition.m_load_parameters["force"] =
                std::make_shared<torchfea::ConcentrateForceParameters>(result.m_gc);
            result.m_work_condition.m_load_parameters["extra"] =
                std::make_shared<torchfea::MomentParameters>(result.m_gc);
            auto &state = states.try_emplace(steps[i], *assembly, result).first->second;
            state.m_jacobian["force"] = at::diag(at::tensor({0.4, 1., 1.}, at::kDouble));
            state.m_jacobian["extra"] = at::tensor({0.6, 0., 0.}, at::kDouble).view({3, 1});
        }
        check(workspace(states).item<double>(), 0.06 * 0.06 * 0.06);
        // The same states cannot sweep 3D translations because the Y translation is fixed.
        const Workspace translations(Workspace::Kind::Space, "tip",
                                     {{0.06, {{"force", 0}}}, {0.06, {{"force", 1}}}, {0.06, {{"force", 2}}}}, steps,
                                     2);
        check(translations(states).item<double>(), 0.);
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
