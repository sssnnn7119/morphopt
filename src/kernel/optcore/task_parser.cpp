#include "optcore/task_parser.h"

#include "codesign/constraints.h"
#include "codesign/offset_boundary_part.h"
#include "codesign/update_offset_boundary_part.h"
#include "optcore/modelparams/fea/body_force.h"
#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/contact.h"
#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/joint.h"
#include "optcore/modelparams/fea/point_load.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/fea/spring.h"
#include "optcore/modelparams/materials/homogeneous_material.h"
#include "optcore/modelparams/parts/box_part.h"
#include "optcore/modelparams/parts/cad_part.h"
#include "optcore/modelparams/parts/inp_part.h"
#include "optcore/workspace.h"
#include "shapeopt/objectivefuncs/boundarys.h"
#include "shapeopt/objectivefuncs/distancesurface.h"
#include "shapeopt/objectivefuncs/shapederivative.h"
#include "shapeopt/objectivefuncs/surfacefairness.h"
#include "shapeopt/objectivefuncs/volumemaximization.h"
#include "shapeopt/strategies.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/cpgeo_surface.h"
#include "shapeopt/surfaces/mesh_surface.h"
#include "shapeopt/update_boundary_part.h"
#include "simp/objectivefuncs/boundarys.h"
#include "simp/objectivefuncs/densityfield.h"
#include "simp/objectivefuncs/sensitivity.h"
#include "simp/objectivefuncs/volfrac.h"
#include "simp/simpmaterial.h"
#include "simp/update_simpmaterial.h"
#include "utils/validation.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <string_view>
#include <tuple>
#include <typeinfo>

namespace morphopt
{
    namespace fs = std::filesystem;
    using detail::require;

    TaskParser::TaskParser(const std::filesystem::path &p_path)
        : m_directory(std::filesystem::absolute(p_path).parent_path())
    {
        std::ifstream stream(p_path);
        if (!stream)
        {
            throw std::runtime_error("Cannot open task: " + p_path.string());
        }
        m_document = Json::parse(stream);
    }

    Controller TaskParser::parse(std::optional<ObjectiveFunction> p_objective) const
    {
        auto [nodes, history] = prepare_assets(p_objective.has_value());
        auto params = parse_params(nodes);
        Solver solver(nodes.at("solver").at("params").value("task_step_list", std::vector<std::vector<std::string>>{}));
        auto updater = parse_updaters(nodes.at("updater").at("params"), params);
        if (!p_objective)
        {
            const auto &settings = nodes.at("objective").at("params");
            p_objective.emplace(parse_objective(settings, params.m_feamodel));
        }
        Controller task(text(m_document, "label"), text(m_document, "result_folder"), std::move(params),
                        std::move(solver), std::move(updater), std::move(*p_objective));
        task.m_history = std::move(history);
        return task;
    }

    namespace
    {
        /// Read a script or STEP model without modifying line endings.
        /// @param[in] p_path Resolved input path.
        /// @param[in] p_kind File type for diagnostics.
        /// @return Original file bytes.
        std::string read_asset(const fs::path &p_path, const std::string &p_kind)
        {
            require(fs::is_regular_file(p_path), "Missing " + p_kind + " file: " + p_path.string());
            std::ifstream stream(p_path, std::ios::binary);
            require(stream.is_open(), "Cannot open " + p_kind + " file: " + p_path.string());
            std::string content(std::istreambuf_iterator<char>(stream), {});
            require(!content.empty(), "Empty " + p_kind + " file: " + p_path.string());
            return content;
        }
    }

    std::string TaskParser::read_step(const Json &p_params)
    {
        require(p_params.contains("file") != p_params.contains("data"),
                "StepImport requires exactly one of file or data");
        if (p_params.contains("file"))
        {
            return read_asset(text(p_params, "file"), "STEP");
        }
        std::string_view data = p_params.at("data").get_ref<const std::string &>();
        constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        require(!data.empty() && data.size() % 4 == 0, "Invalid embedded STEP size");
        data.remove_suffix(data.ends_with("==") ? 2 : data.ends_with("=") ? 1 : 0);
        std::string result;
        result.reserve(data.size() * 3 / 4);
        unsigned int bits = 0, pending = 0;
        for (const char c : data)
        {
            const auto index = alphabet.find(c);
            if (index == std::string_view::npos)
            {
                throw std::invalid_argument("Invalid embedded STEP character");
            }
            bits = (bits << 6) | static_cast<unsigned int>(index);
            pending += 6;
            if (pending >= 8)
            {
                pending -= 8;
                result.push_back(static_cast<char>((bits >> pending) & 255));
            }
        }
        return result;
    }

    TaskParser::PreparedTask TaskParser::prepare_assets(bool p_compiled) const
    {
        auto document = m_document;
        auto &root = document.at("root");
        require(text(root, "kind") == "problem", "Expected problem root");
        auto &children = root.at("children");
        std::set<std::string> kinds{"geometry", "loads", "steps", "materials", "solver", "updater", "objective"};
        auto nodes = Json::object();
        History history;
        const auto file = [&](const std::string &p_name)
        {
            const auto path = (m_directory / p_name).lexically_normal();
            return std::tuple{path.string(), history.add_asset(path, path)};
        };
        for (auto &archive : children)
        {
            const auto kind = text(archive, "kind");
            require(kinds.erase(kind) == 1, "Unknown or duplicate component: " + kind);
            if (!p_compiled && kind == "objective" && archive.at("params").contains("objective_function") &&
                archive.at("params").at("objective_function").contains("variables"))
            {
                auto &runtime = nodes[kind] = archive;
                auto &variables = runtime.at("params").at("objective_function").at("variables");
                auto &archived = archive.at("params").at("objective_function").at("variables");
                for (auto &[name, variable] : variables.items())
                {
                    if (variable.at("type") != "python")
                    {
                        continue;
                    }
                    require(variable.contains("file") != variable.contains("source"),
                            "Python variable " + name + " requires exactly one of file or source");
                    fs::path filename = name + ".py";
                    if (variable.contains("file"))
                    {
                        filename = m_directory / text(variable, "file");
                        variable.erase("file");
                        variable["source"] = read_asset(filename, "Python");
                    }
                    auto &saved = archived.at(name);
                    saved.erase("source");
                    saved["file"] = history.add_asset(filename, text(variable, "source"));
                }
            }
            if (kind != "geometry")
            {
                continue;
            }
            auto &runtime = nodes[kind] = archive;
            auto &parts = runtime.at("children");
            for (std::size_t i = 0; i < parts.size(); ++i)
            {
                auto &part = parts.at(i);
                auto &copy = archive.at("children").at(i);
                if (part.at("params").at("type") == "INPPart")
                {
                    std::tie(part.at("params").at("mesh_file"), copy.at("params").at("mesh_file")) =
                        file(text(part.at("params"), "mesh_file"));
                }
                auto &features = part.at("children");
                for (std::size_t j = 0; j < features.size(); ++j)
                {
                    auto &child = features.at(j);
                    auto &params = child.at("params");
                    auto &saved = copy.at("children").at(j).at("params");
                    if (child.at("kind") == "surface" && params.at("type") == "mesh_surface")
                    {
                        std::tie(params.at("path_stl"), saved.at("path_stl")) = file(text(params, "path_stl"));
                    }
                    else if (child.at("kind") == "cad_operation" && params.at("operation_type") == "StepImport")
                    {
                        saved.erase("filename");
                        if (params.contains("file"))
                        {
                            std::tie(params.at("file"), saved.at("file")) = file(text(params, "file"));
                        }
                        else
                        {
                            auto name = params.value("filename", "");
                            if (name.empty())
                            {
                                name = text(params, "operation_id") + ".step";
                            }
                            saved.erase("data");
                            saved["file"] = history.add_asset(name, read_step(params));
                        }
                    }
                }
            }
        }
        if (!p_compiled)
        {
            if (fs::path(text(document, "result_folder")).is_absolute())
            {
                document["result_folder"] = "outputs/" + text(document, "label");
            }
            history.m_definition = document.dump(2) + "\n";
        }
        // Once the archive is serialized, untouched sections can be moved without copying their subtrees.
        for (auto &node : children)
        {
            const auto kind = text(node, "kind");
            if (!nodes.contains(kind))
            {
                nodes[kind] = std::move(node);
            }
        }
        return {std::move(nodes), p_compiled ? History{} : std::move(history)};
    }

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
            torchfea::api::WorkCondition step(name);
            for (const auto &[load, fields] : values.items())
            {
                require(params.m_feamodel.has_interface(load), "Unknown load: " + load);
                const auto &component = params.m_feamodel.interface(load);
                const auto amplitudes = fields.get<std::vector<double>>();
                if (component.m_parameter_count != 0 || !amplitudes.empty())
                {
                    step.set_load_parameters(load, component.load_parameters(amplitudes));
                }
            }
            params.m_feamodel.add_step(std::move(step));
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
        // Preserve declaration order across all updates for this part.
        std::vector<const Json *> rules;
        for (const auto &update : p_updates)
        {
            if (text(update, "part_name") == part_name)
            {
                for (const auto &rule : update.at("symmetry_constraints"))
                {
                    rules.push_back(&rule);
                }
            }
        }
        for (const auto &child : p_part.at("children"))
        {
            if (child.at("kind") == "surface")
            {
                part->add_surface(parse_surface(child.at("params"), part->m_surfaceinterfaces.size(), rules));
            }
        }
        // A relation may refer to a later surface, so bind rules only after all surfaces exist.
        for (const auto *rule : rules)
        {
            const auto rule_type = text(*rule, "type");
            const auto &params = rule->at("params");
            const auto &surfaces = part->m_surfaceinterfaces;
            const auto index = [&](const char *p_field)
            {
                const auto &value = rule->at(p_field);
                require(value.is_number_integer() && value >= 0 && value < surfaces.size(),
                        "Invalid " + std::string(p_field) + " for " + rule_type + " on " + part_name);
                return value.get<std::size_t>();
            };
            const auto id = index("surface_index");
            auto *surface = surfaces[id].get();
            if (rule_type == "CPGEORelation" || rule_type == "BspRelation")
            {
                const auto target = index("related_surface_index");
                const auto &expected = rule_type == "BspRelation" ? typeid(BspSurface) : typeid(CPGEOSurface);
                require(typeid(*surface) == expected,
                        "Surface type does not match " + rule_type + " on " + surface->m_name);
                part->add_relation(
                    SurfaceRelationConstraint(id, target, params.value("pose", std::array<double, 6>{})));
            }
            else if (rule_type.starts_with("Bsp"))
            {
                auto *bsp = dynamic_cast<BspSurface *>(surface);
                require(bsp != nullptr, "Expected a B-spline surface for " + rule_type + " on " + surface->m_name);
                if (rule_type == "BspMirror")
                {
                    bsp->add_constraint(BspMirrorConstraint{text(params, "plane"), params.value("offset", 0.)});
                }
                else if (rule_type == "BspRotation")
                {
                    bsp->add_constraint(BspRotationalSymmetryConstraint{count(params, "order")});
                }
                else if (rule_type == "BspZMirror")
                {
                    bsp->add_constraint(BspZMirrorConstraint{});
                }
                else if (rule_type == "BspZAntisymmetry")
                {
                    bsp->add_constraint(BspZAntisymmetryConstraint{});
                }
                else if (rule_type == "BspZPeriodic")
                {
                    bsp->add_constraint(BspZPeriodicityConstraint{count(params, "periods")});
                }
                else
                {
                    throw std::invalid_argument("Unsupported symmetry: " + rule_type);
                }
            }
            else if (rule_type == "CPGEOMirror" || rule_type == "CPGEORotation")
            {
                auto *cpgeo = dynamic_cast<CPGEOSurface *>(surface);
                require(cpgeo != nullptr, "Expected a CPGEO surface for " + rule_type + " on " + surface->m_name);
                if (rule_type == "CPGEOMirror")
                {
                    cpgeo->add_constraint(
                        CPGEOMirrorConstraint(text(params, "plane"), params.at("offset").get<double>()));
                    continue;
                }
                std::array<double, 3> axis{};
                if (params.at("axis").is_string())
                {
                    const auto direction = text(params, "axis");
                    const auto dim = std::string_view("xyz").find(direction);
                    require(direction.size() == 1 && dim < 3, "Invalid rotation axis");
                    axis[dim] = 1;
                }
                else
                {
                    axis = xyz(params, "axis");
                }
                cpgeo->add_constraint(
                    CPGEORotationalSymmetryConstraint(axis, count(params, "order"), xyz(params, "center")));
            }
            else
            {
                throw std::invalid_argument("Unsupported symmetry: " + rule_type);
            }
        }
        return part;
    }

    std::unique_ptr<BaseSurface> TaskParser::parse_surface(const Json &p_params, std::size_t p_index,
                                                           const std::vector<const Json *> &p_rules)
    {
        const auto surface = text(p_params, "type");
        const auto name = "surface_" + std::to_string(p_index);
        if (surface == "mesh_surface")
        {
            require(!p_params.value("is_updatable", false), "STL surfaces are fixed");
            return MeshSurface::initialize_from_stl_file(name, text(p_params, "path_stl"));
        }
        require(surface == "cpgeo_cylinder" || surface == "cpgeo_sphere" || surface == "bsp_cylinder",
                "Unsupported surface: " + surface);
        const bool active = p_params.value("is_updatable", true);
        const auto radius = positive(p_params, "r0"), size = positive(p_params, "seed_size");
        const auto location = xyz(p_params, "init_location");
        if (surface == "cpgeo_sphere")
        {
            return CPGEOSurface::initialize_sphere(name, active, radius, size, location);
        }
        const auto length = positive(p_params, "length");
        const auto wave = p_params.value("perturbation_L", -1.);
        if (surface == "cpgeo_cylinder")
        {
            return CPGEOSurface::initialize_cylinder(name, active, radius, length, size, location, wave,
                                                     p_params.at("fix_end_caps").get<bool>());
        }
        // Derive grid divisibility from the registered symmetries before generating the net.
        int u = 1, v = 1;
        for (const auto *rule : p_rules)
        {
            if (rule->at("surface_index") != p_index)
            {
                continue;
            }
            if (rule->at("type") == "BspRotation")
            {
                u = std::lcm(u, count(rule->at("params"), "order"));
            }
            else if (rule->at("type") == "BspZPeriodic")
            {
                v = std::lcm(v, count(rule->at("params"), "periods"));
            }
        }
        return BspSurface::initialize_cylinder(
            name, active, radius, length, size, u > 1 ? u : p_params.value("num_U_ratio", 1),
            v > 1 ? v : p_params.value("num_V_ratio", 1), p_params.value("degree", 3), location, wave);
    }

    std::shared_ptr<Part> TaskParser::parse_fixed_part(const Json &p_part, std::vector<Part::Instance> p_instances)
    {
        const auto name = text(p_part, "name");
        const auto &settings = p_part.at("params");
        const auto type = text(settings, "type");
        const auto exterior = settings.value("exterior_surface", "");
        if (type == "INPPart")
        {
            return std::make_shared<INPPart>(name, exterior, text(settings, "mesh_file"),
                                             settings.value("inp_part_name", ""), std::move(p_instances));
        }
        if (type == "BoxPart")
        {
            return std::make_shared<BoxPart>(name, exterior, positive(settings, "length"), positive(settings, "height"),
                                             positive(settings, "depth"), positive(settings, "mesh_size"),
                                             count(settings, "mesh_order"), std::move(p_instances));
        }
        detail::require(type == "CADPart", "Unsupported part: " + type);
        return std::make_shared<CADPart>(name, parse_cad(p_part), count(settings, "mesh_order"), std::move(p_instances),
                                         exterior.empty() ? "extern" : exterior);
    }

    torchfea::api::CADHistory TaskParser::parse_cad(const Json &p_part)
    {
        const auto &settings = p_part.at("params");
        const auto exterior = settings.value("exterior_surface", "");
        const auto surface = exterior.empty() ? "extern" : exterior;
        Json history = {{"version", 1},
                        {"mesh_size", positive(settings, "mesh_size")},
                        {"exterior_surface", surface},
                        {"operations", Json::array()},
                        {"sets", Json::array()}};

        // TorchFEA stores each operation's numeric arguments in constructor order.
        static const std::map<std::string, std::vector<std::string>> fields{
            {"Box", {"x", "y", "z", "dx", "dy", "dz"}},
            {"Wedge", {"x", "y", "z", "dx", "dy", "dz", "ltx"}},
            {"Cylinder", {"x", "y", "z", "dx", "dy", "dz", "radius"}},
            {"Sphere", {"x", "y", "z", "radius"}},
            {"Cone", {"x", "y", "z", "dx", "dy", "dz", "radius1", "radius2"}},
            {"Torus", {"x", "y", "z", "major_radius", "minor_radius"}},
            {"Translate", {"dx", "dy", "dz"}},
            {"Rotate", {"x", "y", "z", "ax", "ay", "az", "angle"}},
            {"Dilate", {"x", "y", "z", "sx", "sy", "sz"}},
            {"Mirror", {"a", "b", "c", "d"}}};
        for (const auto &node : p_part.at("children"))
        {
            if (node.at("kind") != "cad_operation")
            {
                continue;
            }
            const auto &params = node.at("params");
            const auto operation = text(params, "operation_type");
            Json op = {{"type", operation},
                       {"id", text(params, "operation_id")},
                       {"values", Json::array()},
                       {"inputs", Json::array()},
                       {"step", ""}};
            if (operation == "StepImport")
            {
                op["step"] = read_step(params);
            }
            else if (operation == "Fuse" || operation == "Cut" || operation == "Intersect" || operation == "Fragment")
            {
                op["inputs"] = {text(params, "object_id"), text(params, "tool_id")};
            }
            else
            {
                const auto args = fields.find(operation);
                detail::require(args != fields.end(), "Unsupported CAD operation: " + operation);
                if (params.contains("input_id"))
                {
                    op["inputs"].push_back(text(params, "input_id"));
                }
                for (const auto &key : args->second)
                {
                    op["values"].push_back(params.at(key).get<double>());
                }
            }
            history["operations"].push_back(std::move(op));
        }
        return torchfea::api::CADHistory(history.dump());
    }

    std::unique_ptr<BaseFEAComponent> TaskParser::parse_component(const Json &p_node)
    {
        require(text(p_node, "kind") == "fea_component", "Expected FEA component");
        const auto name = text(p_node, "name");
        const auto &params = p_node.at("params");
        const auto type = text(params, "type");
        if (type == "ReferencePoint")
        {
            return std::make_unique<ReferencePoint>(name, xyz(params, "rp_location"),
                                                    params.value("sensitivity", false));
        }
        if (type == "Pressure")
        {
            return std::make_unique<Pressure>(name, text(params, "instance_name"), text(params, "surface_name"));
        }
        if (type == "ContactSelf")
        {
            return std::make_unique<SelfContact>(name, text(params, "instance_name"), text(params, "surface_name"),
                                                 params.value("penalty_threshold_h", 1.5));
        }
        if (type == "Contact")
        {
            return std::make_unique<Contact>(
                name, text(params, "instance_name1"), text(params, "surface_name1"), text(params, "instance_name2"),
                text(params, "surface_name2"), params.value("penalty_threshold_h", 3.),
                params.value("penalty_distance_f", 1e-5), params.value("penalty_factor_f", 40.));
        }
        if (type == "Couple")
        {
            return std::make_unique<Couple>(name, text(params, "instance_name"), text(params, "set_nodes_name"),
                                            text(params, "rp_name"));
        }
        if (type == "BoundaryCondition" || type == "BoundaryConditionRP")
        {
            const auto dofs = params.value("index_dof", Json{0, 1, 2});
            require(dofs.is_array(), "Expected index_dof array");
            for (const auto &dof : dofs)
            {
                require(dof.is_number_integer(), "Expected integer index_dof");
            }
            if (type == "BoundaryConditionRP")
            {
                return std::make_unique<ReferencePointBoundaryCondition>(name, text(params, "rp_name"),
                                                                         dofs.get<std::vector<int64_t>>());
            }
            return std::make_unique<BoundaryCondition>(
                name, text(params, "instance_name"), text(params, "set_nodes_name"), dofs.get<std::vector<int64_t>>());
        }
        if (type == "ConcentratedForce")
        {
            return std::make_unique<ConcentratedForce>(name, text(params, "rp_name"));
        }
        if (type == "ConcentratedMoment")
        {
            return std::make_unique<ConcentratedMoment>(name, text(params, "rp_name"));
        }
        if (type == "Bodyforce")
        {
            return std::make_unique<BodyForce>(name, text(params, "instance_name"), text(params, "element_name"));
        }
        if (type == "SpringToGround")
        {
            return std::make_unique<SpringToGround>(name, text(params, "rp_name"));
        }
        if (type == "SpringBetweenRPs")
        {
            return std::make_unique<SpringBetweenRPs>(name, text(params, "rp_name1"), text(params, "rp_name2"));
        }
        if (type == "SphericalJoint")
        {
            return std::make_unique<SphericalJoint>(name, text(params, "rp_name1"), text(params, "rp_name2"));
        }
        if (type == "SingleDoFJoint")
        {
            return std::make_unique<SingleDoFJoint>(name, text(params, "rp_name1"), text(params, "rp_name2"));
        }
        if (type == "PenaltyDoF")
        {
            require(params.at("s").is_number_integer(), "Expected integer degree of freedom");
            return std::make_unique<PenaltyDoF>(name, text(params, "obj_name"), params.at("s").get<int64_t>(),
                                                params.value("obj_type", "auto"));
        }
        throw std::invalid_argument("Unsupported FEA component: " + type);
    }

    MaterialModels::MaterialParameters TaskParser::parse_material(const Json &p_settings)
    {
        const auto model = text(p_settings, "material_model");
        if (model == "LinearElastic")
        {
            return MaterialModels::LinearElasticParams{positive(p_settings, "E"), p_settings.at("nu").get<double>()};
        }

        if (model == "NeoHookean" || model == "NeoHookeanLnJ")
        {
            const bool simp = p_settings.value("type", "") == "SIMP_BSPFieldMaterials";
            const auto mu = positive(p_settings, simp ? "mumax" : "mu");
            const auto kappa = positive(p_settings, simp ? "kappamax" : "kappa");
            if (model == "NeoHookean")
            {
                return MaterialModels::NeoHookeanParams{mu, kappa};
            }
            return MaterialModels::NeoHookeanLnJParams{mu, kappa};
        }

        const auto kappa = positive(p_settings, "kappa");
        if (model == "MooneyRivlin")
        {
            return MaterialModels::MooneyRivlinParams{p_settings.at("c10").get<double>(),
                                                      p_settings.at("c01").get<double>(), kappa};
        }
        if (model == "Yeoh")
        {
            return MaterialModels::YeohParams{p_settings.at("c1").get<double>(), p_settings.at("c2").get<double>(),
                                              p_settings.at("c3").get<double>(), kappa};
        }
        if (model == "Gent")
        {
            return MaterialModels::GentParams{positive(p_settings, "mu"), positive(p_settings, "Jm"), kappa};
        }
        if (model == "ArrudaBoyce")
        {
            return MaterialModels::ArrudaBoyceParams{positive(p_settings, "mu"), positive(p_settings, "N"), kappa};
        }
        if (model == "Ogden")
        {
            const auto terms = [&](const char *p_name)
            {
                const auto &value = p_settings.at(p_name);
                return value.is_array() ? value.get<std::vector<double>>() : std::vector<double>{value.get<double>()};
            };
            return MaterialModels::OgdenParams{terms("mu"), terms("alpha"), kappa};
        }
        throw std::invalid_argument("Unsupported material model: " + model);
    }

    Updaters TaskParser::parse_updaters(const Json &p_settings, const Params &p_params)
    {
        Updaters updates;
        for (const auto &update : p_settings.at("geometry"))
        {
            const auto name = text(update, "part_name");
            require(p_params.m_geometry.has_interface(name), "Unknown updater part: " + name);
            auto part = std::dynamic_pointer_cast<BoundaryPart>(p_params.m_geometry.interface_ptr(name));
            require(part != nullptr, "Expected BoundaryPart for updater: " + name);
            updates.add_geometry(parse_boundary_update(update, part));
        }
        for (const auto &update : p_settings.at("materials"))
        {
            const auto name = text(update, "material_name");
            auto material = std::dynamic_pointer_cast<SIMP_BSPFieldMaterials>(p_params.m_materials.interface_ptr(name));
            require(material != nullptr, "Expected SIMP material for updater: " + name);
            const auto &strategy = update.at("update_strategy");
            require(text(strategy, "type") == "FixedUpdate", "Unsupported material update strategy");
            const auto &terms = update.at("objective_functions");
            auto updater = std::make_unique<UpdaterSIMPMaterial>(
                material, count(update, "max_step_iter"), positive(update, "max_step_length"),
                std::make_unique<FixedUpdate>(strategy.at("params").value("value", 1.)),
                update.value("if_update", true));
            for (const auto &term : terms)
            {
                const auto type = text(term, "type");
                const auto &params = term.at("params");
                if (type == "Sensitivity")
                {
                    updater->add_objective(std::make_unique<Sensitivity>());
                }
                else if (type == "QuadraticSensitivity")
                {
                    updater->add_objective(std::make_unique<QuadraticSensitivity>(params.value("memory_size", 10)));
                }
                else if (type == "DensityFieldMinimize")
                {
                    updater->add_objective(std::make_unique<DensityFieldMinimize>(params.value("scale", 1e-7)));
                }
                else
                {
                    throw std::invalid_argument("Unsupported material objective: " + type);
                }
            }
            for (const auto &constraint : update.at("constraints"))
            {
                const auto type = text(constraint, "type");
                const auto &settings = constraint.at("params");
                if (type == "MinValue")
                {
                    updater->add_constraint(std::make_unique<MinValue>(
                        settings.at("xmin").get<double>(), settings.value("threshold", 0.), settings.value("p", 3)));
                }
                else if (type == "MaxValue")
                {
                    updater->add_constraint(std::make_unique<MaxValue>(
                        settings.at("xmax").get<double>(), settings.value("threshold", 0.), settings.value("p", 3)));
                }
                else if (type == "VolFrac")
                {
                    const auto block = settings.value("elementname", "");
                    require(block.empty() || block == material->m_elementname,
                            "VolFrac must target the SIMP material block: " + material->m_elementname);
                    updater->add_constraint(std::make_unique<VolFrac>(
                        settings.at("volfrac_min").get<double>(), settings.at("volfrac_max").get<double>(),
                        material->m_elementname, positive(settings, "penalty")));
                }
                else
                {
                    throw std::invalid_argument("Unsupported material constraint: " + type);
                }
            }
            updates.add_material(std::move(updater));
        }
        return updates;
    }

    std::unique_ptr<UpdaterBoundaryPart> TaskParser::parse_boundary_update(const Json &p_update,
                                                                           const std::shared_ptr<BoundaryPart> &p_part)
    {
        const auto &strategy = p_update.at("update_strategy");
        const auto &policy = strategy.at("params");
        std::unique_ptr<UpdateStrategy> schedule;
        const auto type = text(strategy, "type");
        if (type == "FixedUpdate")
        {
            schedule = std::make_unique<FixedUpdate>(policy.value("value", 1.));
        }
        else if (type == "SensitivityShapeUpdate")
        {
            schedule = std::make_unique<SensitivityShapeUpdate>();
        }
        else if (type == "AdaptiveShapeUpdate")
        {
            schedule = std::make_unique<AdaptiveShapeUpdate>(
                count(policy, "max_solves"), policy.at("initial_tolerance").get<double>(),
                policy.at("final_tolerance").get<double>(), positive(policy, "tightening_increment"),
                positive(policy, "violation_tolerance"), positive(policy, "weight_change_limit"));
        }
        else
        {
            throw std::invalid_argument("Unsupported shape update strategy");
        }
        const auto &terms = p_update.at("objective_functions");
        const auto iterations = count(p_update, "max_step_iter");
        const auto length = positive(p_update, "max_step_length");
        std::unique_ptr<UpdaterBoundaryPart> update;
        if (auto offset = std::dynamic_pointer_cast<OffsetBoundaryPart>(p_part))
        {
            update = std::make_unique<UpdaterOffsetBoundaryPart>(offset, iterations, length, std::move(schedule));
        }
        else
        {
            update = std::make_unique<UpdaterBoundaryPart>(p_part, iterations, length, std::move(schedule));
        }
        for (const auto &term : terms)
        {
            const auto type = text(term, "type");
            if (type == "ShapeDerivative")
            {
                update->add_objective(std::make_unique<ShapeDerivative>());
            }
            else if (type == "QuadraticShapeDerivative")
            {
                update->add_objective(
                    std::make_unique<QuadraticShapeDerivative>(term.at("params").value("memory_size", 10)));
            }
            else
            {
                throw std::invalid_argument("Unsupported shape objective: " + type);
            }
        }
        for (const auto &constraint : p_update.at("constraints"))
        {
            const auto type = text(constraint, "type");
            const auto &settings = constraint.at("params");
            if (type == "Fairness")
            {
                update->add_constraint(std::make_unique<Fairness>(positive(settings, "max_curvature")));
            }
            else if (type == "Cylinder")
            {
                update->add_constraint(std::make_unique<Cylinder>(
                    positive(settings, "radius"), positive(settings, "height"), settings.at("bottom").get<double>()));
            }
            else if (type == "MinRadius")
            {
                update->add_constraint(std::make_unique<MinRadius>(positive(settings, "radius")));
            }
            else if (type == "VolumeMaximization")
            {
                auto index = settings.at("surf_idx").get<std::size_t>();
                require(dynamic_cast<const CPGEOSurface *>(p_part->m_surfaceinterfaces.at(index).get()),
                        "VolumeMaximization requires a CPGEO surface");
                update->add_constraint(std::make_unique<VolumeMaximization>(index, settings.value("weight", 1.)));
            }
            else if (type == "InwardCurvatureRadius" || type == "OffsetSurfaceMinThickness")
            {
                std::unique_ptr<OffsetConstraint> term;
                if (type == "InwardCurvatureRadius")
                {
                    auto radius = std::make_unique<InwardCurvatureRadius>();
                    radius->m_margin = settings.value("margin", radius->m_margin);
                    radius->m_margin_ratio = settings.value("margin_ratio", radius->m_margin_ratio);
                    term = std::move(radius);
                }
                else
                {
                    auto thickness = std::make_unique<OffsetSurfaceMinThickness>();
                    if (settings.contains("min_distance") && !settings.at("min_distance").is_null())
                    {
                        thickness->m_min_distance = positive(settings, "min_distance");
                    }
                    thickness->m_search_ratio = settings.value("search_ratio", thickness->m_search_ratio);
                    thickness->m_normal_opposition_thre =
                        settings.value("normal_opposition_thre", thickness->m_normal_opposition_thre);
                    thickness->m_normal_min = settings.value("normal_min", thickness->m_normal_min);
                    thickness->m_normal_max = settings.value("normal_max", thickness->m_normal_max);
                    term = std::move(thickness);
                }
                term->m_surface_start = settings.value("surface_start", term->m_surface_start);
                if (settings.contains("surface_ids") && !settings.at("surface_ids").is_null())
                {
                    term->m_surface_ids = settings.at("surface_ids").get<std::vector<int>>();
                }
                term->m_barrier_thre_ratio = settings.value("barrier_thre_ratio", term->m_barrier_thre_ratio);
                term->m_barrier_ratio = settings.value("barrier_ratio", term->m_barrier_ratio);
                term->m_p = settings.value("p", term->m_p);
                term->m_penalty_scale = settings.value("penalty_scale", term->m_penalty_scale);
                term->m_hard_violation_beta = settings.value("hard_violation_beta", term->m_hard_violation_beta);
                term->m_normal_sign = settings.value("normal_sign", term->m_normal_sign);
                update->add_constraint(std::move(term));
            }
            else if (type == "Distance")
            {
                const auto &matrix = settings.at("min_distance");
                update->add_constraint(std::make_unique<Distance>(matrix.get<std::vector<std::vector<double>>>()));
            }
            else
            {
                throw std::invalid_argument("Unsupported shape constraint: " + type);
            }
        }
        return update;
    }

    std::vector<std::pair<char, std::string>> TaskParser::parse_terms(const std::string &p_expression,
                                                                      const Json &p_variables)
    {
        std::vector<std::pair<char, std::string>> terms;
        std::size_t pos = p_expression.find_first_not_of(" \t\r\n");
        char op = '+';
        if (pos != std::string::npos && (p_expression[pos] == '-' || p_expression[pos] == '+'))
        {
            op = p_expression[pos++];
        }
        std::set<std::string> used;
        while (true)
        {
            pos = p_expression.find_first_not_of(" \t\r\n", pos);
            require(pos != std::string::npos &&
                        (std::isalpha(static_cast<unsigned char>(p_expression[pos])) || p_expression[pos] == '_'),
                    "Expected variable in expression: " + p_expression);
            const auto begin = pos++;
            while (pos < p_expression.size() &&
                   (std::isalnum(static_cast<unsigned char>(p_expression[pos])) || p_expression[pos] == '_'))
            {
                ++pos;
            }
            const auto name = p_expression.substr(begin, pos - begin);
            require(p_variables.contains(name), "Unknown objective variable: " + name);
            used.insert(name);
            terms.emplace_back(op, name);
            pos = p_expression.find_first_not_of(" \t\r\n", pos);
            if (pos == std::string::npos)
            {
                break;
            }
            op = p_expression[pos++];
            require(op == '+' || op == '-', "Only scalar + and - are implemented");
        }

        for (const auto &[name, variable] : p_variables.items())
        {
            require(used.contains(name), "Unused objective variable: " + name);
        }
        return terms;
    }

    ObjectiveFunction TaskParser::parse_objective(const Json &p_settings, const FEAParams &p_fea)
    {
        using Scalar = std::function<at::Tensor(const ObjectiveFunction::States &)>;
        const auto definition = p_settings.value("objective_function", Json::object());
        const auto variables = definition.value("variables", Json::object());
        const auto native = p_settings.value("objective_terms", Json::array());
        require(variables.is_object() && native.is_array(), "Invalid objective declaration");
        Json symbols = Json::object();
        std::string sum;
        auto declare = [&](const std::string &name)
        {
            require(!symbols.contains(name), "Duplicate objective variable: " + name);
            symbols[name] = true;
            sum += (sum.empty() ? "" : " + ") + name;
        };
        for (std::size_t i = 0; i < native.size(); ++i)
        {
            declare("term_" + std::to_string(i));
        }
        for (const auto &[name, variable] : variables.items())
        {
            declare(name);
        }
        require(!symbols.empty(), "Missing objective variables");
        const auto expression = definition.value("expression", sum);
        auto terms = parse_terms(expression, symbols);
        std::map<std::string, Scalar> functions;
        std::vector<std::string> steps;
        std::map<std::string, Displacement> displacements;
        std::map<std::string, PythonVariable> python;
        const auto append_step = [&steps, &p_fea](const std::string &p_name)
        {
            require(p_fea.m_work_conditions.contains(p_name), "Unknown objective step: " + p_name);
            if (std::ranges::find(steps, p_name) == steps.end())
            {
                steps.push_back(p_name);
            }
        };
        for (const auto &[name, variable] : variables.items())
        {
            const auto type = text(variable, "type");
            if (type == "displacement")
            {
                const std::array<std::string, 6> components{"ux", "uy", "uz", "rx", "ry", "rz"};
                const auto component = std::ranges::find(components, text(variable, "component"));
                require(component != components.end(), "Invalid component: " + name);
                const auto step = text(variable, "step");
                const auto point = text(variable, "reference_point");
                require(p_fea.has_interface<ReferencePoint>(point), "Unknown reference point: " + point);
                append_step(step);
                displacements.emplace(name,
                                      Displacement{step, point, static_cast<int>(component - components.begin())});
            }
            else if (type == "python")
            {
                PythonVariable callback;
                callback.m_function = text(variable, "function");
                callback.m_source = text(variable, "source");
                callback.m_steps = variable.at("steps").get<std::vector<std::string>>();
                std::set<std::string> seen_steps;
                require(!callback.m_steps.empty(), "Expected distinct steps: " + name);
                for (const auto &step : callback.m_steps)
                {
                    require(seen_steps.insert(step).second, "Expected distinct steps: " + name);
                    append_step(step);
                }
                std::set<std::pair<std::string, std::size_t>> seen_loads;
                const auto &parameters = variable.at("loads");
                require(parameters.is_array(), "Expected loads array: " + name);
                for (const auto &pair : parameters)
                {
                    require(pair.is_array() && pair.size() == 2 && pair.at(0).is_string() &&
                                pair.at(1).is_number_integer(),
                            "Expected [load, index] in " + name);
                    const auto load = pair.at(0).get<std::string>();
                    require(pair.at(1) >= 0, "Invalid load parameter: " + load);
                    const auto index = pair.at(1).get<std::size_t>();
                    require(seen_loads.emplace(load, index).second, "Repeated load parameter: " + load);
                    callback.m_loads.emplace_back(load, index);
                }
                python.emplace(name, std::move(callback));
            }
            else
            {
                throw std::invalid_argument("Unsupported variable type: " + type);
            }
        }
        if (python.empty())
        {
            functions.insert(displacements.begin(), displacements.end());
            displacements.clear();
        }
        std::vector<std::pair<std::string, Displacement>> measurements;
        std::set<std::string> names;
        std::vector<std::string> loads;
        auto request = [&](const std::string &p_load)
        {
            if (std::ranges::find(loads, p_load) == loads.end())
            {
                loads.push_back(p_load);
            }
        };
        for (const auto &load : p_settings.value("jacobian_needed", std::vector<std::string>{}))
        {
            request(load);
        }
        auto displacement = [&](const Json &p_term) -> std::optional<Displacement>
        {
            const auto step = p_term.value("step_name", "");
            const auto point = p_term.value("reference_point_name", "");
            const std::array<std::string_view, 6> components{"ux", "uy", "uz", "rx", "ry", "rz"};
            const auto name = p_term.value("component", "");
            const auto component = std::ranges::find(components, name);
            if (!p_fea.m_work_conditions.contains(step) || !p_fea.has_interface<ReferencePoint>(point) ||
                component == components.end())
            {
                return std::nullopt;
            }
            return Displacement{step, point, static_cast<int>(component - components.begin())};
        };
        bool positive_weight = !variables.empty();
        for (std::size_t i = 0; i < native.size(); ++i)
        {
            const auto &term = native.at(i);
            const auto symbol = "term_" + std::to_string(i);
            const auto type = text(term, "type");
            const auto weight = term.value("weight", 1.);
            require(std::isfinite(weight) && weight >= 0., "Invalid objective weight");
            positive_weight |= weight > 0.;
            if (type == "displacement")
            {
                const auto response = displacement(term);
                require(response.has_value(), "Invalid displacement objective: " + term.dump());
                const auto direction = term.value("direction", "target");
                require(direction == "target" || direction == "maximize" || direction == "minimize",
                        "Unknown displacement direction: " + direction);
                const double target = direction == "target" ? term.value("target", 0.) : 0.;
                const double coefficient = direction == "maximize" ? -weight : weight;
                functions.emplace(symbol,
                                  [response = *response, coefficient, target,
                                   squared = direction == "target"](const ObjectiveFunction::States &p_states)
                                  {
                                      auto value = response(p_states);
                                      return coefficient * (squared ? (value - target).square() : value);
                                  });
            }
            else if (type == "workspace")
            {
                static const std::map<std::string, Workspace::Kind> kinds{
                    {"workspace_plane", Workspace::Kind::Plane},
                    {"workspace_space", Workspace::Kind::Space},
                    {"workspace_rotation", Workspace::Kind::Rotation},
                    {"workspace_pose", Workspace::Kind::Pose}};
                const auto kind = term.value("kind", "workspace_plane");
                require(kinds.contains(kind), "Unknown workspace kind: " + kind);
                const auto scale = term.value("normalization", 1.);
                require(std::isfinite(scale) && scale > 0., "Workspace normalization must be positive");
                std::vector<Workspace::Input> inputs;
                std::set<std::pair<std::string, int64_t>> seen;
                for (const auto &entry : term.at("inputs"))
                {
                    Workspace::Input input{positive(entry, "upper"), {}};
                    for (const auto &parameter : entry.at("parameters"))
                    {
                        require(parameter.is_array() && parameter.size() == 2 && parameter[0].is_string() &&
                                    parameter[1].is_number_integer(),
                                "Expected workspace [load, index]");
                        const auto load = parameter[0].get<std::string>();
                        const auto index = parameter[1].get<int64_t>();
                        require(p_fea.has_interface(load) && index >= 0 &&
                                    static_cast<std::size_t>(index) < p_fea.interface(load).m_parameter_count,
                                "Invalid workspace load parameter: " + load);
                        require(seen.emplace(load, index).second, "Repeated workspace load parameter: " + load);
                        input.m_parameters.emplace_back(load, index);
                        request(load);
                    }
                    inputs.push_back(std::move(input));
                }
                auto steps = term.at("case_names").get<std::vector<std::string>>();
                for (const auto &step : steps)
                {
                    require(p_fea.m_work_conditions.contains(step), "Unknown workspace case: " + step);
                }
                const int order = term.contains("gauss_order") ? count(term, "gauss_order") : 2;
                const auto point = text(term, "reference_point_name");
                require(p_fea.has_interface<ReferencePoint>(point), "Unknown reference point: " + point);
                Workspace workspace(kinds.at(kind), point, std::move(inputs), std::move(steps), order);
                functions.emplace(
                    symbol, [workspace = std::move(workspace), weight, scale](const ObjectiveFunction::States &p_states)
                    { return -weight * workspace(p_states) / scale; });
            }
            else
            {
                throw std::invalid_argument("Unsupported objective term: " + type);
            }
        }
        require(positive_weight, "Expected a positive objective weight");
        for (std::size_t i = 0; i < terms.size(); ++i)
        {
            names.insert("objective_" + std::to_string(i));
        }
        for (const auto &term : p_settings.value("metrics_terms", Json::array()))
        {
            require(text(term, "type") == "displacement", "Unsupported metric term");
            // Optional editor entries may still be missing their step, point or component.
            const auto response = displacement(term);
            if (!response)
            {
                continue;
            }
            auto name = term.value("name", "");
            if (name.empty())
            {
                name = std::to_string(measurements.size());
            }
            require(names.insert(name).second, "Duplicate metric: " + name);
            append_step(response->m_step);
            measurements.emplace_back(name, *response);
        }
        if (!native.empty())
        {
            steps = p_fea.m_steps;
        }
        if (functions.empty())
        {
            ObjectiveFunction objective(std::move(steps), std::move(python), std::move(displacements),
                                        std::move(terms));
            // The prefix keeps observations separate from named objective variables.
            for (const auto &[name, response] : measurements)
            {
                objective.m_metric_names.push_back(name);
                objective.m_displacements.emplace("#" + name, response);
            }
            objective.m_expression = expression;
            return objective;
        }

        // Each backend differentiates its own terms on the same equilibria. Keep
        // expression positions intact for signed metrics, including repeated names.
        auto function = [functions = std::move(functions), measurements = std::move(measurements),
                         terms](const ObjectiveFunction::States &p_states, const DesignVariables &)
        {
            std::map<std::string, at::Tensor> values;
            for (const auto &[name, evaluate] : functions)
            {
                values.emplace(name, evaluate(p_states));
            }
            at::Tensor total;
            std::vector<double> contributions(terms.size());
            for (std::size_t i = 0; i < terms.size(); ++i)
            {
                const auto &[op, name] = terms[i];
                if (const auto it = values.find(name); it != values.end())
                {
                    const auto value = op == '-' ? -it->second : it->second;
                    contributions[i] = value.item<double>();
                    total = total.defined() ? total + value : value;
                }
            }
            ObjectiveFunction::Result result(std::move(total), std::move(contributions));
            for (const auto &[name, response] : measurements)
            {
                result.m_measurements.emplace_back(name, response(p_states).item<double>());
            }
            return result;
        };
        ObjectiveFunction objective(std::move(steps), std::move(function), std::move(loads));
        objective.m_expression = expression;
        objective.m_python = std::move(python);
        objective.m_displacements = std::move(displacements);
        objective.m_terms = std::move(terms);
        return objective;
    }

    std::string TaskParser::text(const Json &p_object, const std::string &p_key)
    {
        const auto &value = p_object.at(p_key);
        require(value.is_string() && !value.get_ref<const std::string &>().empty(), "Invalid " + p_key);
        return value.get<std::string>();
    }

    double TaskParser::positive(const Json &p_object, const std::string &p_key)
    {
        const auto &value = p_object.at(p_key);
        require(value.is_number() && value > 0 && std::isfinite(value.get<double>()), "Invalid " + p_key);
        return value.get<double>();
    }

    int TaskParser::count(const Json &p_object, const std::string &p_key)
    {
        const auto &value = p_object.at(p_key);
        require(value.is_number_integer() && value > 0 && value <= std::numeric_limits<int>::max(), "Invalid " + p_key);
        return value.get<int>();
    }

    std::array<double, 3> TaskParser::xyz(const Json &p_object, const std::string &p_key)
    {
        const auto &values = p_object.at(p_key);
        require(values.is_array() && values.size() == 3, "Expected three entries in " + p_key);
        for (const auto &value : values)
        {
            require(value.is_number() && std::isfinite(value.get<double>()), "Invalid coordinate in " + p_key);
        }
        return values.get<std::array<double, 3>>();
    }
}
