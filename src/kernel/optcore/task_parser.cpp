#include "optcore/task_parser.h"
#include "optcore/modelparams/fea/boundary_condition.h"
#include "optcore/modelparams/fea/contact.h"
#include "optcore/modelparams/fea/couple.h"
#include "optcore/modelparams/fea/pressure.h"
#include "optcore/modelparams/fea/reference_point.h"
#include "optcore/modelparams/materials/homogeneous_material.h"
#include "shapeopt/objectivefuncs/boundarys.h"
#include "shapeopt/objectivefuncs/distancesurface.h"
#include "shapeopt/objectivefuncs/shapederivative.h"
#include "shapeopt/objectivefuncs/surfacefairness.h"
#include "shapeopt/strategies.h"
#include "shapeopt/update_boundary_part.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <fstream>
#include <limits>
#include <set>

namespace morphopt
{
    using detail::require;

    TaskParser::TaskParser(const std::filesystem::path &p_path)
    {
        std::ifstream stream(p_path);
        if (!stream)
        {
            throw std::runtime_error("Cannot open task: " + p_path.string());
        }
        m_document = Json::parse(stream);
    }

    void TaskParser::override_execution(const std::string &p_device, const std::string &p_output)
    {
        if (!p_output.empty())
        {
            m_document["result_folder"] = p_output;
        }
        if (p_device.empty())
        {
            return;
        }
        m_document["device"] = p_device;
        for (auto &node : m_document.at("root").at("children"))
        {
            if (node.at("kind") == "solver")
            {
                node.at("params")["num_process"] = 1;
                node.at("params")["process_devices"] = Json::array({p_device});
            }
            else if (node.at("kind") == "updater")
            {
                node.at("params")["device"] = p_device;
            }
        }
    }

    void TaskParser::save(const std::filesystem::path &p_path) const
    {
        std::ofstream output(p_path);
        output << m_document.dump(2) << '\n';
        output.close();
        require(output.good(), "Cannot save task: " + p_path.string());
    }

    Controller TaskParser::parse(std::optional<ObjectiveFunction> p_objective) const
    {
        require(!m_document.contains("updater_device"), "Set device in the updater node");
        const auto &root = m_document.at("root");
        require(text(root, "kind") == "problem", "Expected problem root");
        const std::set<std::string> kinds{"geometry", "loads", "steps", "materials", "solver", "updater", "objective"};
        auto nodes = Json::object();
        for (const auto &node : root.at("children"))
        {
            const auto kind = text(node, "kind");
            require(kinds.contains(kind) && !nodes.contains(kind), "Unknown or duplicate component: " + kind);
            nodes[kind] = node;
        }
        auto params = parse_params(nodes);
        auto solver = parse_solver(nodes.at("solver").at("params"));
        auto updater = parse_updaters(nodes.at("updater").at("params"), params);
        auto objective = p_objective ? std::move(*p_objective)
                                     : parse_objective(nodes.at("objective").at("params").at("objective_function"),
                                                       params.m_feamodel);
        return Controller(text(m_document, "label"), text(m_document, "result_folder"), text(m_document, "device"),
                          std::move(params), std::move(solver), std::move(updater), std::move(objective));
    }

    Params TaskParser::parse_params(const Json &p_nodes)
    {
        Params params;
        for (const auto &node : p_nodes.at("geometry").at("children"))
        {
            params.m_geometry.add_part(parse_part(node));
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
            for (const auto &[load, amplitudes] : values.items())
            {
                require(amplitudes.is_array(), "Invalid parameter count for " + load);
                for (const auto &value : amplitudes)
                {
                    require(value.is_number(), "Invalid amplitude for " + load);
                }
            }
            params.m_feamodel.add_step(name, values.get<FEAParams::StepValues>());
        }
        for (const auto &node : p_nodes.at("materials").at("children"))
        {
            require(text(node, "kind") == "material", "Expected material");
            const auto &settings = node.at("params");
            const auto type = text(settings, "type");
            require(type == "HomogeneousMaterial", "Unsupported material: " + type);
            require(text(settings, "material_model") == "NeoHookeanLnJ",
                    "Unsupported material model: " + text(node, "name"));
            require(settings.value("elementname", "").empty(), "Only whole-part materials are supported");
            MaterialModels::NeoHookeanLnJParams model{positive(settings, "mu"), positive(settings, "kappa")};
            params.m_materials.add_material(std::make_unique<HomogeneousMaterial>(
                text(node, "name"), text(settings, "part_name"), model, positive(settings, "density"),
                settings.value("sensitivity", false)));
        }
        return params;
    }

    std::shared_ptr<BoundaryPart> TaskParser::parse_part(const Json &p_part)
    {
        require(text(p_part, "kind") == "part", "Expected part");
        const auto &settings = p_part.at("params");
        const auto type = text(settings, "type");
        require(type == "BoundaryPart", "Unsupported part: " + type);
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
                require(kind == "surface", "Unknown part child: " + kind);
            }
        }
        auto part = std::make_shared<BoundaryPart>(text(p_part, "name"), text(settings, "exterior_surface"),
                                                   positive(settings, "fea_seed_size"), count(settings, "mesh_order"),
                                                   std::move(instances));
        for (const auto &child : p_part.at("children"))
        {
            if (child.at("kind") != "surface")
            {
                continue;
            }
            const auto &params = child.at("params");
            const auto surface = text(params, "type");
            require(surface == "cpgeo_cylinder", "Unsupported surface: " + surface);
            const auto name = "surface_" + std::to_string(part->m_surfaceinterfaces.size());
            part->add_surface(std::make_unique<CPGEOSurface>(
                name, params.at("is_updatable").get<bool>(), positive(params, "r0"), positive(params, "length"),
                positive(params, "seed_size"), xyz(params, "init_location"), params.at("perturbation_L").get<double>(),
                params.at("fix_end_caps").get<bool>()));
        }
        return part;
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
            return std::make_unique<SelfContact>(name, text(params, "instance_name"), text(params, "surface_name"));
        }
        if (type == "Couple")
        {
            return std::make_unique<Couple>(name, text(params, "instance_name"), text(params, "set_nodes_name"),
                                            text(params, "rp_name"));
        }
        if (type == "BoundaryCondition")
        {
            const auto &dofs = params.at("index_dof");
            require(dofs.is_array() && !dofs.empty(), "Missing index_dof");
            for (const auto &dof : dofs)
            {
                require(dof.is_number_integer() && dof >= 0 && dof <= 2, "Invalid index_dof");
            }
            return std::make_unique<BoundaryCondition>(
                name, text(params, "instance_name"), text(params, "set_nodes_name"), dofs.get<std::vector<int64_t>>());
        }
        throw std::invalid_argument("Unsupported FEA component: " + type);
    }

    Solver TaskParser::parse_solver(const Json &p_settings)
    {
        auto devices = p_settings.at("process_devices").get<std::vector<std::string>>();
        const auto &size = p_settings.at("num_process");
        require(size.is_number_integer() && size == devices.size(), "num_process must match process_devices");
        return Solver(std::move(devices), p_settings.value("task_step_list", std::vector<std::vector<std::string>>{}));
    }

    Updaters TaskParser::parse_updaters(const Json &p_settings, Params &p_params)
    {
        Updaters updates(text(p_settings, "device"));
        require(p_settings.at("materials").empty(), "Material updates are not implemented");
        for (const auto &update : p_settings.at("geometry"))
        {
            const auto name = text(update, "part_name");
            require(p_params.m_geometry.has_interface(name), "Unknown updater part: " + name);
            auto part = std::dynamic_pointer_cast<BoundaryPart>(p_params.m_geometry.interface_ptr(name));
            require(part != nullptr, "Expected BoundaryPart for updater: " + name);
            updates.add_geometry(parse_boundary_update(update, part));
        }
        return updates;
    }

    std::unique_ptr<UpdaterBoundaryPart> TaskParser::parse_boundary_update(const Json &p_update,
                                                                           const std::shared_ptr<BoundaryPart> &p_part)
    {
        const auto &strategy = p_update.at("update_strategy");
        require(text(strategy, "type") == "AdaptiveShapeUpdate", "Unsupported update strategy");
        const auto &policy = strategy.at("params");
        auto adaptive = std::make_unique<AdaptiveShapeUpdate>(
            count(policy, "max_solves"), policy.at("initial_tolerance").get<double>(),
            policy.at("final_tolerance").get<double>(), positive(policy, "tightening_increment"),
            positive(policy, "violation_tolerance"), positive(policy, "weight_change_limit"));
        const auto &terms = p_update.at("objective_functions");
        require(terms.is_array() && terms.size() == 1 && text(terms.at(0), "type") == "ShapeDerivative",
                "Expected one ShapeDerivative");
        const auto &term = terms.at(0).at("params");
        require(term.is_object() && term.empty(), "ShapeDerivative expects no parameters");
        auto update = std::make_unique<UpdaterBoundaryPart>(p_part, count(p_update, "max_step_iter"),
                                                            positive(p_update, "max_step_length"), std::move(adaptive),
                                                            std::make_unique<ShapeDerivative>());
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
            else if (type == "Distance")
            {
                const auto &matrix = settings.at("min_distance");
                require(matrix.is_array(), "Invalid min_distance row count");
                for (const auto &row : matrix)
                {
                    require(row.is_array(), "Invalid min_distance column count");
                    for (const auto &value : row)
                    {
                        require(value.is_number(), "Invalid min_distance value");
                    }
                }
                update->add_constraint(std::make_unique<Distance>(matrix.get<std::vector<std::vector<double>>>()));
            }
            else
            {
                throw std::invalid_argument("Unsupported shape constraint: " + type);
            }
        }
        for (const auto &mirror : p_update.at("symmetry_constraints"))
        {
            const auto &index = mirror.at("surface_index");
            const auto &params = mirror.at("params");
            require(text(mirror, "type") == "CPGEOMirror" && index.is_number_unsigned() &&
                        params.at("offset").is_number(),
                    "Invalid CPGEO mirror");
            update->add_mirror({index.get<std::size_t>(), text(params, "plane"), params.at("offset").get<double>()});
        }
        return update;
    }

    std::vector<std::pair<char, std::string>> TaskParser::parse_terms(const std::string &p_expression,
                                                                      const Json &p_variables)
    {
        std::vector<std::pair<char, std::string>> terms;
        std::size_t pos = p_expression.find_first_not_of(" \t\r\n");
        char op = '+';
        if (pos != std::string::npos && p_expression[pos] == '-')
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

    ObjectiveFunction TaskParser::parse_objective(const Json &p_definition, const FEAParams &p_fea)
    {
        const auto &variables = p_definition.at("variables");
        require(variables.is_object() && !variables.empty(), "Missing objective variables");
        const auto expression = text(p_definition, "expression");
        auto terms = parse_terms(expression, variables);
        std::vector<std::string> steps, loads;
        std::map<std::string, Displacement> displacements;
        std::map<std::string, PythonVariable> python;
        auto append = [](auto &p_names, const std::string &p_name)
        {
            if (std::ranges::find(p_names, p_name) == p_names.end())
            {
                p_names.push_back(p_name);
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
                append(steps, step);
                displacements.emplace(name,
                                      Displacement{step, point, static_cast<int>(component - components.begin())});
            }
            else if (type == "python")
            {
                PythonVariable callback;
                callback.m_function = text(variable, "function");
                callback.m_source = text(variable, "source");
                require(!variable.contains("file"), "Only inline Python variables are supported");
                variable.at("steps").get_to(callback.m_steps);
                std::set<std::string> seen_steps;
                require(!callback.m_steps.empty(), "Expected distinct steps: " + name);
                for (const auto &step : callback.m_steps)
                {
                    require(seen_steps.insert(step).second, "Expected distinct steps: " + name);
                    append(steps, step);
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
                    append(loads, load);
                }
                python.emplace(name, std::move(callback));
            }
            else
            {
                throw std::invalid_argument("Unsupported variable type: " + type);
            }
        }
        if (!python.empty())
        {
            ObjectiveFunction objective(std::move(steps), std::move(python), std::move(loads), std::move(displacements),
                                        std::move(terms));
            objective.m_expression = expression;
            return objective;
        }

        // Resolve each name once. Capture only owned data so the parser can be destroyed before the solve.
        std::vector<Displacement> responses;
        std::vector<std::pair<char, std::size_t>> operations;
        std::map<std::string, std::size_t> indices;
        for (const auto &[op, name] : terms)
        {
            const auto [it, inserted] = indices.emplace(name, responses.size());
            if (inserted)
            {
                responses.push_back(displacements.at(name));
            }
            operations.emplace_back(op, it->second);
        }
        auto function = [responses = std::move(responses), operations = std::move(operations)](
                            const ObjectiveFunction::States &p_states, const DesignVariables &)
        {
            std::vector<at::Tensor> values;
            values.reserve(responses.size());
            for (const auto &response : responses)
            {
                const auto &state = p_states.at(response.m_step);
                const auto &assembly = state.apply();
                const auto begin = assembly.get_rgc_slice(response.m_reference_point).first;
                values.push_back(assembly.gc_to_rgc(state.m_gc).select(0, begin + response.m_component));
            }
            at::Tensor total;
            std::vector<double> contributions;
            contributions.reserve(operations.size());
            for (const auto &[op, index] : operations)
            {
                const auto term = op == '-' ? -values[index] : values[index];
                contributions.push_back(term.item<double>());
                total = total.defined() ? total + term : term;
            }
            return ObjectiveFunction::Result(std::move(total), std::move(contributions));
        };
        ObjectiveFunction objective(std::move(steps), std::move(function));
        objective.m_expression = expression;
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
