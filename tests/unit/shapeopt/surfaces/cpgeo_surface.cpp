#include "optcore/task_parser.h"
#include "shapeopt/boundary_part.h"
#include "shapeopt/surfaces/cpgeo_surface.h"

#include <ATen/ATen.h>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>
#include <set>
#include <utility>

/// Check a spherical cavity's winding, optional symmetry and cap-free restart.
///
/// @return Zero if the archived controls can be restored at their updated positions.
int main()
{
    using namespace morphopt;
    const auto definition = Json::parse(R"({
        "kind": "part", "name": "body",
        "params": {"type": "BoundaryPart", "fea_seed_size": 1.0, "mesh_order": 1, "exterior_surface": "surface_0_All"},
        "children": [{"kind": "surface", "params": {
            "type": "cpgeo_sphere", "r0": 4.0, "seed_size": 1.0, "init_location": [1.0, -2.0, 3.0]
        }}]
    })");
    const auto file =
        fs::temp_directory_path() / ("morphopt-sphere-" + std::to_string(std::random_device{}()) + ".cpgeo");
    for (bool symmetric : {false, true})
    {
        const auto part = TaskParser::parse_part(definition);
        const auto &boundary = dynamic_cast<const BoundaryPart &>(*part);
        auto &sphere = dynamic_cast<CPGEOSurface &>(*boundary.m_surfaceinterfaces.at(0));
        if (!sphere.m_is_updatable || sphere.has_caps() || !sphere.m_fixed.empty() ||
            boundary.m_node_sets != std::set<std::string>{"surface_0_All"})
        {
            throw std::runtime_error("Unexpected spherical surface sets or design flags");
        }
        for (const auto &[x, y, z] : sphere.m_initial.m_vertices)
        {
            if (std::abs(std::hypot(x - 1., y + 2., z - 3.) - 4.) > 1e-12)
            {
                throw std::runtime_error("Incorrect center or radius of the initial sphere");
            }
        }
        if (symmetric)
        {
            sphere.add_constraint(CPGEOMirrorConstraint("xz", -2.));
        }
        sphere.reinitialize();
        if (!sphere.m_rebuilt || !sphere.m_initial.m_vertices.empty() || !sphere.m_initial.m_faces.empty() ||
            sphere.cap_nodes() != BaseSurface::Caps{})
        {
            throw std::runtime_error("Sphere did not transfer the initial mesh to its live model");
        }
        if (sphere.m_faces.empty() || sphere.m_faces.size() != 2 * sphere.m_nodes.size() - 4)
        {
            throw std::runtime_error("Invalid spherical cavity topology");
        }
        const auto controls = sphere.control_points();
        const auto center = at::tensor({1., -2., 3.}, at::kDouble);
        if (symmetric)
        {
            const auto offset = controls - center;
            const auto reflected = offset * at::tensor({1., -1., 1.}, at::kDouble);
            if (!at::cdist(offset, reflected).lt(1e-6).any(1).all().item<bool>())
            {
                throw std::runtime_error("Missing mirrored sphere control across y = -2");
            }
        }
        const auto radial = sphere.map_design_nodes(controls) - center;
        // Remeshing may change the sampling. Check the fit against the requested sphere.
        if (!(radial.norm(2, 1) - 4.).abs().le(.5 * sphere.m_init_size).all().item<bool>())
        {
            throw std::runtime_error("Fitted sphere deviates by more than half the control point spacing");
        }
        if (!((sphere.node_normals(controls) * radial).sum(1) < 0).all().item<bool>())
        {
            throw std::runtime_error("Spherical cavity normals must point inward");
        }
        const auto moved = controls + at::tensor({.01, 0., 0.}, at::kDouble);
        // The grouped maps must retain query order and read the current trial controls on every call.
        const auto geometry = sphere.grouped_basis(sphere.m_reference, false, controls.device());
        const auto derivatives = sphere.grouped_basis(sphere.m_reference, true, controls.device());
        const auto fields = geometry(controls);
        if (!at::allclose(fields.select(1, 0), sphere.map_design_nodes(controls), 1e-10, 1e-10) ||
            !at::allclose(geometry(moved).select(1, 0), sphere.map_design_nodes(moved), 1e-10, 1e-10) ||
            !at::allclose(fields.narrow(1, 1, 2), derivatives(controls).narrow(1, 0, 2), 1e-10, 1e-10))
        {
            throw std::runtime_error("Grouped CPGEO positions or tangents differ from the reference samples");
        }
        sphere.set_control_points(moved);
        if (!at::equal(sphere.control_points(), controls))
        {
            throw std::runtime_error("Accepted controls changed the frozen equilibrium before refresh");
        }
        // Save the accepted model while the equilibrium still holds the previous coordinates.
        sphere.save(file);
        auto imported = CPGEOSurface::initialize_from_file("surface_0", false, file, 1.);
        if (symmetric)
        {
            imported->add_constraint(CPGEOMirrorConstraint("xz", -2.));
        }
        imported->reinitialize();
        if (imported->m_is_updatable || imported->has_caps() || imported->m_rebuilt ||
            !at::allclose(imported->control_points(), moved) ||
            !std::ranges::equal(imported->reference_nodes(), sphere.reference_nodes()))
        {
            throw std::runtime_error("Imported CPGEO must retain the knots and the accepted controls");
        }
        sphere.reinitialize();
        if (sphere.m_rebuilt || !at::allclose(sphere.control_points(), moved) ||
            sphere.m_evaluated != sphere.evaluate(sphere.reference_nodes()))
        {
            throw std::runtime_error("A translation must refresh the control state without reconstruction");
        }
        // The checkpoint carries its own symmetry, even when the task has no generators.
        auto restored = CPGEOSurface::initialize_sphere("surface_0", true, 4., 1., {1., -2., 3.});
        restored->reinitialize(file);
        fs::remove(file);
        const auto &before = *sphere.m_snapshot->m_options.m_constraints;
        const auto &after = *restored->m_snapshot->m_options.m_constraints;
        const bool has_symmetry = restored->m_snapshot->m_symmetry.m_relation_count != 0;
        if (restored->m_rebuilt || restored->m_faces != sphere.m_faces || !restored->m_initial.m_vertices.empty() ||
            restored->has_caps() || !restored->fixed_indices().empty() || has_symmetry != symmetric ||
            !std::ranges::equal(restored->reference_nodes(), sphere.reference_nodes()) ||
            !std::ranges::equal(std::span(before.m_generators, 12 * before.m_generator_count),
                                std::span(after.m_generators, 12 * after.m_generator_count)) ||
            !at::allclose(restored->control_points(), moved))
        {
            throw std::runtime_error("Sphere checkpoint lost the updated design");
        }
    }

    // The distance to the centerline segment is the radius, including both poles.
    for (const auto &[length, seed] : {std::pair{8., 1.}, {8.01, 1.}, {16., 1.}, {20., 32.}})
    {
        auto free = CPGEOSurface::initialize_cylinder("surface_1", true, 4., length, seed, {1., 2., 3.}, -1., false);
        const auto &mesh = free->m_initial;
        if (free->has_caps() || !free->m_fixed.empty() || mesh.m_faces.size() != 2 * mesh.m_vertices.size() - 4)
        {
            throw std::runtime_error("A free cylinder must be closed and have no pinned controls");
        }
        int poles = 0;
        for (const auto &[x, y, z] : mesh.m_vertices)
        {
            const double center = std::clamp(z, 7., 3. + length - 4.);
            if (std::abs(std::hypot(x - 1., y - 2., z - center) - 4.) > 1e-10)
            {
                throw std::runtime_error("Unexpected radius or length of a free cylinder");
            }
            poles += z == 3. || z == 3. + length;
        }
        if (poles != 2)
        {
            throw std::runtime_error("The two poles must span the total cylinder length");
        }
    }
    // Even at coarse spacing the rounded caps need enough sites for a CPGEO fit.
    auto small = CPGEOSurface::initialize_cylinder("surface_1", true, 2., 4., 1.4, {}, -1., false);
    small->add_constraint(CPGEOMirrorConstraint("xz", 0.));
    small->add_constraint(CPGEOMirrorConstraint("xy", 2.));
    small->reinitialize();
    if (small->m_init_size != 2. / 3. || small->m_nodes.empty() || !small->fixed_indices().empty())
    {
        throw std::runtime_error("Failed to reconstruct a small free cylinder");
    }
    try
    {
        (void)CPGEOSurface::initialize_cylinder("surface_1", true, 4., 7., 1., {}, -1., false);
        throw std::runtime_error("Accepted hemispherical ends shorter than the diameter");
    }
    catch (const std::invalid_argument &)
    {
    }

    // A file-backed task still needs the cylinder's fixed end selections before meshing.
    auto cylinder = CPGEOSurface::initialize_cylinder("surface_0", true, 4., 10., 1.5, {1., 2., 0.}, -1., true);
    cylinder->reinitialize();
    cylinder->save(file);
    auto model = definition;
    model["children"][0]["params"] = {{"type", "cpgeo_file"}, {"file", file.string()}, {"seed_size", 1.5}};
    const auto part = TaskParser::parse_part(model);
    const auto &boundary = dynamic_cast<const BoundaryPart &>(*part);
    auto &imported = dynamic_cast<CPGEOSurface &>(*boundary.m_surfaceinterfaces.at(0));
    fs::remove(file);
    if (!boundary.m_node_sets.contains("surface_0_Bottom") || !boundary.m_node_sets.contains("surface_0_Head") ||
        !std::ranges::equal(imported.fixed_indices(), cylinder->fixed_indices()))
    {
        throw std::runtime_error("Imported cylinder lost its fixed end selections");
    }
    imported.reinitialize();
    imported.m_volume_ids.resize(imported.m_nodes.size());
    std::iota(imported.m_volume_ids.begin(), imported.m_volume_ids.end(), int64_t{0});
    for (const auto &cap : imported.cap_nodes())
    {
        if (cap.size() < 3)
        {
            throw std::runtime_error("Imported cylinder cap does not provide enough coupling nodes");
        }
    }
}
