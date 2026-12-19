#include "optcore/task_parser.h"
#include "shapeopt/boundary_part.h"
#include "shapeopt/surfaces/npz.h"

#include <ATen/ATen.h>
#include <cmath>
#include <random>

/// Check a spherical cavity's winding, optional symmetry and cap-free restart.
///
/// @return Zero if the archived controls can be restored at their updated positions.
int main()
{
    using namespace morphopt;
    const auto part = TaskParser::parse_part(Json::parse(R"({
        "kind": "part", "name": "body",
        "params": {"type": "BoundaryPart", "fea_seed_size": 1.0, "mesh_order": 1, "exterior_surface": "surface_0_All"},
        "children": [{"kind": "surface", "params": {
            "type": "cpgeo_sphere", "r0": 4.0, "seed_size": 1.0, "init_location": [1.0, -2.0, 3.0]
        }}]
    })"));
    const auto &boundary = dynamic_cast<const BoundaryPart &>(*part);
    auto &sphere = dynamic_cast<CPGEOSurface &>(*boundary.m_surfaceinterfaces.at(0));
    if (!sphere.m_is_sphere || !sphere.m_is_updatable || sphere.m_fix_end_caps ||
        boundary.m_node_sets != std::set<std::string>{"surface_0_All"})
    {
        throw std::runtime_error("Unexpected spherical surface sets or design flags");
    }
    const auto file =
        fs::temp_directory_path() / ("morphopt-sphere-" + std::to_string(std::random_device{}()) + ".npz");
    for (bool symmetric : {false, true})
    {
        if (symmetric)
        {
            sphere.m_generators.push_back(CPGEOMirrorConstraint(0, "xz", -2.).m_transform);
        }
        ControlMesh mesh(sphere, {});
        const auto controls = mesh.control_points();
        const auto center = at::tensor(sphere.m_init_location, at::kDouble);
        const auto radial = mesh.map_design_nodes(controls) - center;
        // The fitted CPGEO surface is slightly smaller than the initial lattice.
        const double python_radius = symmetric ? 3.796515 : 3.815311;
        if (!mesh.m_disks.empty() || mesh.m_faces.size() != 2 * mesh.m_nodes.size() - 4 ||
            std::abs(radial.norm(2, 1).mean().item<double>() - python_radius) > 1e-3 ||
            !((mesh.node_normals(controls) * radial).sum(1) < 0).all().item<bool>())
        {
            throw std::runtime_error("Invalid spherical cavity geometry or normals");
        }
        const auto moved = controls + at::tensor({.01, 0., 0.}, at::kDouble);
        mesh.set_control_points(moved);
        mesh.save(file);
        const auto arrays = load_npz(file);
        ControlMesh restored(sphere, file);
        fs::remove(file);
        if (arrays.contains("cap_disks") || arrays.contains("fixed_control_indices") ||
            arrays.contains("correspondence") != symmetric || !at::allclose(restored.control_points(), moved))
        {
            throw std::runtime_error("Sphere checkpoint lost the updated design");
        }
    }
}
