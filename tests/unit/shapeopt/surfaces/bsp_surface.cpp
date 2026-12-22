#include "shapeopt/surfaces/bsp_surface.h"

#include <ATen/ATen.h>
#include <torch/csrc/autograd/autograd.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>
#include <set>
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

    /// Check the closed cylinder without assuming a particular Gmsh node or triangle order.
    void check_shell(BspSurface &p_surface, double p_center_x)
    {
        std::set<std::pair<int, int>> edges;
        for (const auto &face : p_surface.m_faces)
        {
            for (int i = 0; i < 3; ++i)
            {
                const int a = face[i], b = face[(i + 1) % 3];
                if (a == b || !edges.emplace(a, b).second)
                {
                    throw std::runtime_error("BSP shell has a collapsed edge or inconsistent winding");
                }
            }
        }
        for (const auto &[a, b] : edges)
        {
            if (!edges.contains({b, a}))
            {
                throw std::runtime_error("BSP shell has a free edge at a cap or periodic seam");
            }
        }
        if (edges.empty() || p_surface.m_nodes.size() + p_surface.m_faces.size() != edges.size() / 2 + 2)
        {
            throw std::runtime_error("Expected a connected BSP shell with Euler characteristic two");
        }
        p_surface.m_volume_ids.resize(p_surface.m_nodes.size());
        std::iota(p_surface.m_volume_ids.begin(), p_surface.m_volume_ids.end(), int64_t{31});
        const auto caps = p_surface.cap_nodes();
        for (int end = 0; end < 2; ++end)
        {
            std::vector<int64_t> expected;
            int interior = 0;
            for (std::size_t i = 0; i < p_surface.m_nodes.size(); ++i)
            {
                const auto &[x, y, z] = p_surface.m_nodes[i];
                if (std::abs(z - 16. * end) < .001)
                {
                    expected.push_back(p_surface.m_volume_ids[i]);
                    // Exclude the shared rim. A single triangle fan would have only its center.
                    const auto radius = std::hypot(x - p_center_x, y);
                    if (radius > 4. + 1.e-5)
                    {
                        throw std::runtime_error("BSP end disk did not follow the translated control net");
                    }
                    interior += radius < 3.5;
                }
            }
            if (interior < 3 || !std::ranges::is_permutation(caps[end], expected))
            {
                throw std::runtime_error("BSP end set must include the entire meshed disk and rim");
            }
        }
    }

    /// Check side projection, fixed caps and the retained fairness reference after restart.
    void check_sampling()
    {
        auto surface = BspSurface::initialize_cylinder("boundary", true, 4., 16., 1.);
        surface->reinitialize();
        check_shell(*surface, 0.);
        const auto original = surface->control_points();
        const auto controls = surface->control_points().requires_grad_(true);
        const auto nodes = surface->map_design_nodes(controls);
        const auto mesh = at::from_blob(surface->m_nodes.data(), {int64_t(surface->m_nodes.size()), 3}, at::kDouble);
        // The Newton projection stops at a tangential residual of .01. Both tangent lengths exceed 10 here.
        if (!at::allclose(nodes, mesh, 0., .001))
        {
            throw std::runtime_error("Projected BSP nodes disagree with the Gmsh boundary");
        }
        const auto z = mesh.select(1, 2);
        const auto side = (z > 1.e-5) & (z < 16. - 1.e-5);
        const auto cap_loss = nodes.index({~side}).sum();
        const auto derivative = torch::autograd::grad({cap_loss}, {controls}).front();
        check(derivative.abs().max().item<double>(), 0.);

        // Uniform axial controls at z = 0, 1, ..., 16 reproduce the linear coordinate
        // on the interior spans. Moving row 8 by one unit therefore gives the cardinal
        // cubic basis B3(z - 8) at each matched node, independent of circumferential angle.
        auto shifted = original.clone();
        shifted.view({surface->m_rows, surface->m_columns, 3})[8].select(1, 0).add_(1.);
        const auto distance = (nodes.select(1, 2) - 8.).abs();
        const auto expected = ((2. - distance).relu().pow(3) - 4. * (1. - distance).relu().pow(3)) / 6.;
        const auto displacement = (surface->map_design_nodes(shifted) - nodes).select(1, 0);
        check((displacement - expected).abs().max().item<double>(), 0.);

        const auto normals = surface->node_normals(controls);
        check((normals.norm(2, 1) - 1).abs().max().item<double>(), 0.);
        const auto radial = nodes.index({side}).slice(1, 0, 2);
        const auto inward = -radial / radial.norm(2, 1, true);
        if (!(normals.index({side}).slice(1, 0, 2) * inward).sum(1).gt(.999).all().item<bool>())
        {
            throw std::runtime_error("BSP wall normals must point towards the axis");
        }
        check((normals.index({z < 1.e-5}).select(1, 2) - 1).abs().max().item<double>(), 0.);
        check((normals.index({z > 16. - 1.e-5}).select(1, 2) + 1).abs().max().item<double>(), 0.);

        const auto coarse_count = surface->m_nodes.size();
        surface->set_control_points(original + at::tensor({3., 0., 0.}, at::kDouble));
        surface->reinitialize({}, .6);
        check_shell(*surface, 3.);
        if (surface->m_nodes.size() <= coarse_count)
        {
            throw std::runtime_error("A finer FE mesh size must refine the BSP shell independently of its controls");
        }
        const auto path =
            fs::temp_directory_path() / ("morphopt-bsp-" + std::to_string(std::random_device{}()) + ".npz");
        surface->save(path);
        auto restored = BspSurface::initialize_cylinder("boundary", true, 4., 16., 1.);
        restored->reinitialize(path);
        auto imported = BspSurface::initialize_from_file("imported", false, path, 1.3);
        fs::remove(path);
        imported->reinitialize();
        if (imported->m_is_updatable || imported->m_rows != surface->m_rows ||
            imported->m_columns != surface->m_columns || imported->m_degree != surface->m_degree ||
            !imported->m_initial_controls.equal(surface->m_controls))
        {
            throw std::runtime_error("Imported BSP must use the archived control net as the new fairness reference");
        }
        check_shell(*imported, 3.);
        if (!surface->m_initial_controls.equal(original) || !restored->m_initial_controls.equal(original) ||
            !restored->m_controls.equal(surface->m_controls))
        {
            throw std::runtime_error("BSP refresh or restart changed the current or reference control net");
        }
        check_shell(*restored, 3.);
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
