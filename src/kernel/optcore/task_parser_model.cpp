#include "optcore/task_parser.h"
#include "optcore/modelparams/materials/homogeneous_material.h"
#include "codesign/offset_boundary_part.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/mesh_surface.h"
#include <numeric>
#include "simp/simpmaterial.h"

namespace morphopt
{
    using detail::require;

    Params TaskParser::parse_params(const Json &p_nodes)
    {
        Params params;
        for (const auto &node : p_nodes.at("geometry").at("children"))
        {
            params.m_geometry.add_part(parse_part(node, p_nodes.at("updater").at("params").at("geometry")));
        }
        for (const auto &node : p_nodes.at("loads").at("children"))
        {
            params.m_feamodel.add_component(parse_component(node));
        }
        const auto &steps = p_nodes.at("steps").at("params").at("step_values");
        require(steps.is_object() && !steps.empty(), "No load cases");
        for (const auto &[name, values] : steps.items())
        {
            require(values.is_object(), "Invalid load case: " + name);
            params.m_feamodel.add_step(name, values.get<FEAParams::StepValues>());
        }
        for (const auto &node : p_nodes.at("materials").at("children"))
        {
            require(text(node, "kind") == "material", "Expected material");
            const auto &settings = node.at("params");
            const auto type = text(settings, "type");
            const auto name = text(node, "name");
            const auto part = text(settings, "part_name");
            const auto density = positive(settings, "density");
            if (type == "HomogeneousMaterial")
            {
                params.m_materials.add_material(std::make_shared<HomogeneousMaterial>(
                    name, part, parse_material(settings), density, settings.value("sensitivity", false),
                    settings.value("elementname", "")));
            }
            else if (type == "SIMP_BSPFieldMaterials")
            {
                const auto &bounds = settings.at("bounding_box");
                require(bounds.is_array() && bounds.size() == 6, "Expected six bounding box coordinates");
                params.m_materials.add_material(std::make_shared<SIMP_BSPFieldMaterials>(
                    name, part, parse_material(settings), density, positive(settings, "simp_ratio_min"),
                    bounds.get<std::array<double, 6>>(), positive(settings, "simp_field_resolution"),
                    count(settings, "degree"), settings.at("initial_ratio").get<double>(),
                    settings.value("voidpenalfactor", 0.), settings.at("materialpenalty").get<int>(),
                    text(settings, "elementname")));
            }
            else
            {
                throw std::invalid_argument("Unsupported material: " + type);
            }
        }
        return params;
    }

    std::shared_ptr<Part> TaskParser::parse_mesh_part(const Json &p_request)
    {
        const auto updates = p_request.value("geometry", Json::array());
        auto part = parse_part(p_request.at("part"), updates);
        if (auto *boundary = dynamic_cast<BoundaryPart *>(part.get()))
        {
            for (const auto &update : updates)
            {
                if (text(update, "part_name") == part->m_name)
                {
                    bind_symmetries(*boundary, update.at("symmetry_constraints"));
                }
            }
        }
        return part;
    }

    std::shared_ptr<Part> TaskParser::parse_part(const Json &p_part, const Json &p_updates)
    {
        require(text(p_part, "kind") == "part", "Expected part");
        const auto &settings = p_part.at("params");
        const auto type = text(settings, "type");
        std::vector<Part::Instance> instances;
        for (const auto &child : p_part.at("children"))
        {
            const auto kind = text(child, "kind");
            if (kind == "instance")
            {
                const auto &params = child.at("params");
                instances.push_back({text(child, "name"), xyz(params, "translation"), xyz(params, "rotation")});
            }
            else
            {
                require((type == "CADPart" && kind == "cad_operation") ||
                            ((type == "BoundaryPart" || type == "OffsetBoundaryPart") && kind == "surface"),
                        "Unknown part child: " + kind);
            }
        }
        if (type != "BoundaryPart" && type != "OffsetBoundaryPart")
        {
            return parse_fixed_part(p_part, std::move(instances));
        }
        const auto part_name = text(p_part, "name");
        const auto exterior = text(settings, "exterior_surface");
        const auto seed = positive(settings, "fea_seed_size");
        const auto order = count(settings, "mesh_order");
        std::shared_ptr<BoundaryPart> part;
        if (type == "OffsetBoundaryPart")
        {
            part = std::make_shared<OffsetBoundaryPart>(part_name, exterior, seed, order,
                                                        positive(settings, "shell_thickness"),
                                                        count(settings, "num_layers"), std::move(instances));
        }
        else
        {
            part = std::make_shared<BoundaryPart>(part_name, exterior, seed, order, std::move(instances));
        }
        for (const auto &child : p_part.at("children"))
        {
            if (child.at("kind") != "surface")
            {
                continue;
            }
            const auto &params = child.at("params");
            const auto surface = text(params, "type");
            const auto index = part->m_surfaceinterfaces.size();
            const auto name = "surface_" + std::to_string(index);
            if (surface == "mesh_surface")
            {
                require(!params.value("is_updatable", false), "STL surfaces are fixed");
                part->add_surface(MeshSurface::initialize_from_stl_file(name, text(params, "path_stl")));
                continue;
            }
            require(surface == "cpgeo_cylinder" || surface == "cpgeo_sphere" || surface == "bsp_cylinder",
                    "Unsupported surface: " + surface);
            const bool active = params.value("is_updatable", true);
            const auto radius = positive(params, "r0"), size = positive(params, "seed_size");
            const auto location = xyz(params, "init_location");
            if (surface == "cpgeo_sphere")
            {
                part->add_surface(std::make_unique<CPGEOSurface>(name, active, radius, size, location));
                continue;
            }
            const auto length = positive(params, "length");
            const auto wave = params.value("perturbation_L", -1.);
            if (surface == "cpgeo_cylinder")
            {
                part->add_surface(std::make_unique<CPGEOSurface>(name, active, radius, length, size, location, wave,
                                                                 params.at("fix_end_caps").get<bool>()));
                continue;
            }
            // Derive grid divisibility from the registered symmetries before generating the net.
            int u = 1, v = 1;
            for (const auto &update : p_updates)
            {
                if (text(update, "part_name") != part_name)
                {
                    continue;
                }
                for (const auto &rule : update.at("symmetry_constraints"))
                {
                    if (rule.at("surface_index") != index)
                    {
                        continue;
                    }
                    if (rule.at("type") == "BspRotation")
                    {
                        u = std::lcm(u, count(rule.at("params"), "order"));
                    }
                    if (rule.at("type") == "BspZPeriodic")
                    {
                        v = std::lcm(v, count(rule.at("params"), "periods"));
                    }
                }
            }
            auto bsp = std::make_unique<BspSurface>(name, active);
            bsp->initialize_cylinder(radius, length, size, u > 1 ? u : params.value("num_U_ratio", 1),
                                     v > 1 ? v : params.value("num_V_ratio", 1), params.value("degree", 3), location,
                                     wave);
            part->add_surface(std::move(bsp));
        }
        return part;
    }
}
