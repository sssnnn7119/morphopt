#include "shapeopt/surfaces/bsp_surface.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

#include <cmath>
#include <numeric>
#include <random>
#include <stdexcept>

namespace
{
    using namespace morphopt;

    /// Compare one value to its analytic reference.
    ///
    /// @param[in] p_actual Computed value.
    /// @param[in] p_expected Expected value.
    void check(double p_actual, double p_expected)
    {
        if (!std::isfinite(p_actual) || std::abs(p_actual - p_expected) > 1.e-9)
        {
            throw std::runtime_error("BSP mismatch: " + std::to_string(p_actual) + " versus " +
                                     std::to_string(p_expected));
        }
    }

    /// Verify the clamped and periodic product basis through second order.
    void check_basis()
    {
        const auto surface = BspSurface::initialize_cylinder("boundary", false, 2., 16., 1.);
        if (surface->m_name != "boundary" || surface->m_is_updatable)
        {
            throw std::runtime_error("BSP factory lost the surface name or update flag");
        }
        check(surface->m_rows, 17);
        check(surface->m_columns, 12);
        const auto [ids, weights] = surface->basis(21, 24);
        check(ids.size(0), 16);
        check(ids.size(1), 21 * 24);
        check((weights[0].sum(0) - 1).abs().max().item<double>(), 0.);
        check(weights.slice(0, 1).sum(1).abs().max().item<double>(), 0.);

        // Independent cubic B-spline coefficients at axial u=.15 and angular v=.125.
        constexpr int sample = 3 * 24 + 2;
        check(ids[0][sample].item<int64_t>(), 2 * 12 + 1);
        check(weights[0][0][sample].item<double>(), .1215 / 48.);
        check(weights[1][0][sample].item<double>(), -5.67 / 48.);
        check(weights[2][0][sample].item<double>(), -.1215 * 1.5);
        check(weights[3][0][sample].item<double>(), 176.4 / 48.);
        check(weights[4][0][sample].item<double>(), 5.67 * 1.5);
        check(weights[5][0][sample].item<double>(), .1215 * 72.);

        const auto gathered = surface->m_controls.index_select(0, ids.flatten()).view({16, 21 * 24, 3});
        const auto mapped = (gathered * weights.unsqueeze(-1)).sum(1);
        check(mapped[0][0][2].item<double>(), 0.);
        check(mapped[0][-1][2].item<double>(), 16.);
        const auto normals = at::linalg_cross(mapped[1], mapped[2]);
        if (!(normals.slice(1, 0, 2) * mapped[0].slice(1, 0, 2)).sum(1).gt(0).all().item<bool>())
        {
            throw std::runtime_error("BSP cylinder normal must face outwards");
        }
    }

    /// Check volume-node order, differentiable cap centers and the retained fairness reference after restart.
    void check_sampling()
    {
        auto surface = BspSurface::initialize_cylinder("boundary", true, 2., 16., 1.);
        surface->reinitialize();
        const auto count = surface->control_count();
        const auto width = surface->m_columns;
        check(count, 17 * 12);
        check(surface->m_nodes.size(), count + 2);
        check(surface->m_faces.size(), 2 * count);

        surface->m_volume_ids.resize(surface->m_nodes.size());
        std::iota(surface->m_volume_ids.begin(), surface->m_volume_ids.end(), int64_t{31});
        const auto [bottom, head] = surface->cap_nodes();
        const auto cap_size = static_cast<std::size_t>(width + 1);
        if (!surface->has_caps() || bottom.size() != cap_size || head.size() != cap_size || bottom.front() != 31 ||
            head.front() != 31 + count - width || bottom.back() != 31 + count || head.back() != 31 + count + 1)
        {
            throw std::runtime_error("BSP cap selections lost the volume node order");
        }
        const auto controls = surface->control_points().requires_grad_(true);
        const auto nodes = surface->map_design_nodes(controls);
        // At the periodic seam the bottom ring uses cubic weights [1, 4, 1] / 6 across the wrap.
        const auto loss = nodes[width - 1][0] + nodes[-2][2] - nodes[-1][2];
        const auto derivative = torch::autograd::grad({loss}, {controls}).front();
        auto expected = at::zeros_like(controls);
        expected.narrow(0, 0, 3).select(1, 0).copy_(at::tensor({1., 4., 1.}, at::kDouble) / 6.);
        expected.narrow(0, 0, width).select(1, 2).fill_(1. / width);
        expected.narrow(0, count - width, width).select(1, 2).fill_(-1. / width);
        check((derivative - expected).abs().max().item<double>(), 0.);
        const auto normals = surface->node_normals(controls);
        const auto radial = nodes.narrow(0, 0, count).slice(1, 0, 2);
        const auto inward = -radial / radial.norm(2, 1, true);
        check((normals.narrow(0, 0, count).slice(1, 0, 2) - inward).abs().max().item<double>(), 0.);
        check(normals[-2][2].item<double>(), 1.);
        check(normals[-1][2].item<double>(), -1.);

        const auto original = surface->control_points();
        surface->set_control_points(original + at::tensor({3., 0., 0.}, at::kDouble));
        surface->reinitialize();
        check(surface->m_faces.size(), 2 * count);
        check(surface->m_nodes.at(count)[0], 3.);
        const auto path =
            fs::temp_directory_path() / ("morphopt-bsp-" + std::to_string(std::random_device{}()) + ".npz");
        surface->save(path);
        auto restored = BspSurface::initialize_cylinder("boundary", true, 2., 16., 1.);
        restored->reinitialize(path);
        fs::remove(path);
        if (!surface->m_initial_controls.equal(original) || !restored->m_initial_controls.equal(original) ||
            !restored->m_controls.equal(surface->m_controls) || restored->m_faces != surface->m_faces)
        {
            throw std::runtime_error("BSP refresh or restart changed the reference net or topology");
        }
        check(restored->m_nodes.at(count)[0], 3.);
    }

    /// Check fixed rows, reflection, rotation and the differentiability of projected controls.
    void check_symmetry()
    {
        auto surface = BspSurface::initialize_cylinder("boundary", true, 2., 16., 1., 1, 1, 3, {0., 0., 3.});
        surface->add_constraint(BspZMirrorConstraint{});
        surface->add_constraint(BspRotationalSymmetryConstraint{4});
        const auto reference = surface->m_controls.view({17, 12, 3});
        const auto trial = (reference + 1).requires_grad_(true);
        const auto projected = surface->project(trial, reference);
        check((projected[0] - reference[0]).abs().max().item<double>(), 0.);
        check((projected[-1] - reference[-1]).abs().max().item<double>(), 0.);
        check(projected[4][0][2].item<double>(), 7.);
        check(projected[8][0][2].item<double>(), 11.);
        check(projected[8][3][0].item<double>(), projected[8][0][1].item<double>());
        check(projected[8][3][1].item<double>(), -projected[8][0][0].item<double>());
        const auto gradient = torch::autograd::grad({projected[8][3][1]}, {trial}).front();
        check(gradient[8][0][0].item<double>(), -1.);
        check(gradient[0].abs().sum().item<double>(), 0.);

        auto symmetry = BspSurface::initialize_cylinder("boundary", true, 2., 16., 1.);
        symmetry->add_constraint(BspMirrorConstraint{"xz", 0.});
        const auto mirror = symmetry->project(trial);
        check(mirror[7][0][0].item<double>(), mirror[7][-1][0].item<double>());
        check(mirror[7][0][1].item<double>(), -mirror[7][-1][1].item<double>());
        auto antisymmetry = BspSurface::initialize_cylinder("boundary", true, 2., 16., 1., 1, 1, 3, {0., 2., 3.});
        antisymmetry->add_constraint(BspZAntisymmetryConstraint{});
        const auto opposite = antisymmetry->project(trial);
        check(opposite[6][1][1].item<double>() + opposite[10][9][1].item<double>(), 4.);
        check(opposite[6][1][2].item<double>() + opposite[10][9][2].item<double>(), 22.);
    }

    /// Check reserved guard rows, repeated axial blocks and the wrapping controls.
    void check_periodicity()
    {
        auto surface = BspSurface::initialize_cylinder("boundary", true, 2., 24., 1., 5, 3, 3, {}, 12.);
        check(surface->m_columns, 60);
        check(surface->m_rows, 25);
        check(surface->m_controls[-1][0].item<double>(), 2.08);
        surface->add_constraint(BspZPeriodicityConstraint{3});
        auto trial = surface->m_controls.view({25, 60, 3}).clone();
        trial[5][0][0] = 4.;
        const auto projection = surface->project(trial);
        for (int row : {5, 9, 13, 17})
        {
            check(projection[row][0][0].item<double>(), 4.);
            check(projection[row][0][2].item<double>(), row);
        }
        try
        {
            surface->add_constraint(BspZPeriodicityConstraint{5});
            throw std::runtime_error("Accepted a periodicity incompatible with the axial span count");
        }
        catch (const std::invalid_argument &)
        {
        }
    }
}

/// Exercise the cylinder generator, derivative stencils and hard projections.
///
/// @return Zero after all checks pass.
int main()
{
    check_basis();
    check_sampling();
    check_symmetry();
    check_periodicity();
}
