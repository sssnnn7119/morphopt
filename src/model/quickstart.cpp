#include "quickstart.h"
#include "validation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace morphopt::model
{
    static int pressure_channel(const Json &value, bool chinese)
    {
        static const Json bounds{{"type", "int"}, {"minimum", 1}, {"maximum", std::numeric_limits<int>::max()}};
        if (!valid_number(value, bounds))
        {
            throw std::invalid_argument(chinese ? "压力通道编号须为正整数。"
                                                : "Pressure channels must be positive integers.");
        }
        return value.get<int>();
    }

    void sync_pressures(Json &options, bool chinese)
    {
        if (options.at("method") == "simp")
        {
            return;
        }
        std::vector<std::string> channels;
        for (const auto &row : options.at("layers"))
        {
            for (const auto &value : row.at("pressure_channels"))
            {
                channels.push_back(std::to_string(pressure_channel(value, chinese)));
            }
        }
        for (auto &objective : options.at("objectives"))
        {
            auto &current = objective.at("pressures_kpa");
            Json pressures = Json::object();
            for (const auto &key : channels)
            {
                pressures[key] = current.value(key, 0.);
            }
            current = std::move(pressures);
        }
    }

    std::vector<Cavity> cavity_layout(const Json &options, bool chinese)
    {
        const auto &layers = options.at("layers");
        const double wall = options.value("wall", 0.), radius = options.value("radius", 0.);
        std::vector<Cavity> cavities;
        double bottom = 0.;
        if (layers.empty() || layers.size() > 8 || wall <= 0 || radius <= 0)
        {
            throw std::invalid_argument(chinese ? "请设置正的半径和壁厚，并定义 1 至 8 层腔体。"
                                                : "Set a positive radius, wall and 1–8 layers.");
        }
        for (int i = 0; i < layers.size(); ++i)
        {
            const auto &layer = layers.at(i);
            const auto &channels = layer.at("pressure_channels");
            const int count = layer.at("chambers").get<int>();
            const bool ring = layer.at("arrangement") == "ring", sphere = layer.at("shape") == "sphere";
            const double length = layer.value("length", 0.), r = layer.value("radius", 0.),
                         d = layer.value("center_radius", 0.),
                         phase = layer.value("phase_degrees", 0.) * std::numbers::pi / 180.;
            auto invalid = [&](const char *en, const char *zh)
            {
                throw std::invalid_argument((chinese ? "第 " : "Layer ") + std::to_string(i + 1) +
                                            (chinese ? " 层 · " : " · ") + (chinese ? zh : en));
            };
            if (count < 1 || count > 8 || count != channels.size())
            {
                invalid("Assign one channel to each of 1–8 cavities.", "请为每个腔体分配一个通道（1 至 8 腔）。");
            }
            if (length <= 4 * wall || r <= 0. || d < 0. || (sphere && 2 * r > length - 2 * wall))
            {
                invalid("Check the radii and layer length (> 4 × wall).", "检查半径和层长（须大于 4 倍壁厚）。");
            }
            for (int j = 0; j < count; ++j)
            {
                const int channel = pressure_channel(channels.at(j), chinese);
                const double angle = ring ? phase + 2. * std::numbers::pi * j / count : phase;
                const double distance = ring || count == 1 ? d : d * (2. * j / (count - 1) - 1.);
                const double x = distance * std::cos(angle), y = distance * std::sin(angle);
                if (std::abs(distance) + r + wall > radius + 1e-9)
                {
                    invalid("Insufficient outer wall.", "外壁厚度不足。");
                }
                for (const auto &other : cavities)
                {
                    if (i == other.layer && std::hypot(x - other.x, y - other.y) + 1e-9 < r + other.radius + wall)
                    {
                        invalid("Insufficient wall between adjacent cavities.", "腔体之间的壁厚不足。");
                    }
                }
                cavities.push_back(Cavity{i, channel, x, y, bottom + wall, r, length - 2 * wall, sphere});
            }
            bottom += length;
        }
        return cavities;
    }

    // A contact-force objective needs access to the differentiable TorchFEA state.
    // Preserve mixed objectives by emitting one ordinary Python variable per term.
    static Json contact_objective(const Json &terms)
    {
        auto variables = Json::object();
        std::string expression;
        for (const auto &term : terms)
        {
            std::string source = "import torch\n\ndef evaluate(states):\n";
            const auto weight = term.at("weight").dump();
            auto loads = Json::array(), steps = Json::array();
            if (term.at("type") == "workspace")
            {
                steps = term.at("case_names");
                const auto kind = text(term, "kind");
                const auto axes = kind == "workspace_plane"      ? "[0,2]"
                                  : kind == "workspace_rotation" ? "[3,4,5]"
                                  : kind == "workspace_pose"     ? "[0,2,4]"
                                                                 : "[0,1,2]";
                auto groups = Json::array();
                for (const auto &input : term.at("inputs"))
                {
                    groups.push_back(input.at("parameters"));
                    for (const auto &pair : input.at("parameters"))
                    {
                        loads.push_back(pair);
                    }
                }
                const double half = term.at("inputs")[0]["upper"].get<double>() * .5;
                const double divisor = term.at("normalization").get<double>() * (kind == "workspace_plane"      ? 2.
                                                                                 : kind == "workspace_rotation" ? 24.
                                                                                                                : 3.);
                source += "    from itertools import product\n    from numpy.polynomial.legendre import leggauss\n";
                source += "    axes = " + std::string(axes) + "\n";
                source += "    groups = " + groups.dump() + "\n";
                source += "    cases = iter(" + steps.dump() + ")\n";
                source +=
                    "    weights = leggauss(" + term.at("gauss_order").dump() + ")[1] * " + Json(half).dump() + "\n";
                source += R"(    dim = len(axes)
    integral = 0.0
    for axis, side in product(range(dim), (-1, 1)):
        for sample in product(weights, repeat=dim-1):
            state = states[next(cases)]
            assembly = state.apply()
            start, end = assembly.get_rgc_slice("RP_tip")
            motion = assembly.gc_to_rgc(state.gc)[start:end][axes]
            rows = assembly.get_free_rgc_indices()
            keep = (rows >= start) & (rows < end)
            def column(pairs):
                values = sum(state.jacobian[load][:, k] for load, k in pairs)
                return values.new_zeros(end-start).index_copy(0, rows[keep]-start, values[keep])[axes]
            a = column(groups[(axis+1)%dim])
            weight = side * float(sample[0])
            if dim == 2:
                if axis == 1:
                    weight = -weight
                flux = motion[0]*a[1] - motion[1]*a[0]
            else:
                b = column(groups[(axis+2)%dim])
                weight *= float(sample[1])
                if axes == [3,4,5]:
                    motion = motion - motion**3/36 - motion * (motion.square().sum()-motion.square())/12
                flux = torch.dot(motion, torch.linalg.cross(a, b))
            integral = integral + weight * flux
    return -)" + weight + " * abs(integral) / " +
                          Json(divisor).dump() + "\n";
            }
            else
            {
                const auto step = text(term, "step_name");
                steps.push_back(step);
                source += "    state = states['" + step + "']\n    assembly = state.apply()\n";
                if (term.at("type") == "contact")
                {
                    source += "    force = assembly.assemble_rgc_force(state.gc)\n    start, end = "
                              "assembly.get_rgc_slice('object-1')\n    response = force[start:end].reshape(-1, 3)[:, "
                              "0].sum().abs()\n";
                }
                else
                {
                    static const std::vector<std::string> axes{"ux", "uy", "uz", "rx", "ry", "rz"};
                    const auto index = std::ranges::find(axes, text(term, "component")) - axes.begin();
                    source += "    start, _ = assembly.get_rgc_slice('RP_tip')\n    response = "
                              "assembly.gc_to_rgc(state.gc)[start + " +
                              std::to_string(index) + "]\n";
                }
                source += "    return " + weight + " * (response - " + term.at("target").dump() + ").square()\n";
            }
            auto key = "loss_" + std::to_string(variables.size());
            expression += (expression.empty() ? "" : " + ") + key;
            variables[key] = Json{
                {"type", "python"}, {"steps", steps}, {"loads", loads}, {"function", "evaluate"}, {"source", source}};
        }
        return {{"objective_function", Json{{"variables", variables}, {"expression", expression}}}};
    }

    Json quick_document(const Json &options, bool chinese)
    {
        auto trimmed = [](std::string s)
        {
            const char *space = " \t\n\r";
            s.erase(s.find_last_not_of(space) + 1);
            s.erase(0, s.find_first_not_of(space));
            return s;
        };
        const auto label = trimmed(text(options, "label")), folder = trimmed(text(options, "result_folder"));
        if (label.empty() || folder.empty())
        {
            throw std::invalid_argument(chinese ? "请输入名称和结果目录。" : "Enter a name and output folder.");
        }
        const bool simp = options.at("method") == "simp";
        const auto &goals = options.at("objectives");
        const double wall = options.value("wall", 0.), radius = options.value("radius", 0.),
                     mesh = options.value("mesh_size", 0.), mu = options.value("mu", 0.),
                     kappa = options.value("kappa", 0.), height = options.value("height", 0.),
                     depth = options.value("depth", 0.), ratio = options.value("volume_fraction", 0.);
        if (mesh <= 0 || mu <= 0 || kappa <= 0)
        {
            throw std::invalid_argument(chinese ? "网格尺寸和材料参数须为正。"
                                                : "Mesh size and material parameters must be positive.");
        }
        const auto cavities = simp ? std::vector<Cavity>{} : cavity_layout(options, chinese);
        const double length = simp ? options.value("length", 0.) : cavities.back().z + cavities.back().length + wall;
        if (simp && (ratio <= 0 || ratio >= 1 || length <= 0 || height <= 0 || depth <= 0 ||
                     std::ceil(length / mesh) * std::ceil(height / mesh) * std::ceil(depth / mesh) > 100000))
        {
            throw std::invalid_argument(
                chinese ? "请检查体积分数、尺寸与网格密度（最多 100000 个单元）。"
                        : "Check volume fraction, size and mesh density (100000 elements maximum).");
        }
        auto make = [](const std::string &family, const std::string &name, const std::string &type, const Json &values)
        {
            auto entry = make_node(family, type, name);
            entry["params"].update(values);
            return entry;
        };
        auto parts = Json::array(), loads = Json::array(), materials = Json::array();
        auto load = [&](const std::string &type, const std::string &name, const Json &params)
        { loads.push_back(make("fea_component", name, type, params)); };
        const auto material = [&](const std::string &name)
        {
            materials.push_back(make("material", name + "_material", "HomogeneousMaterial",
                                     {{"part_name", name}, {"mu", mu}, {"kappa", kappa}}));
        };
        if (simp)
        {
            parts.push_back(make(
                "part", "body", "BoxPart",
                {{"length", length}, {"height", height}, {"depth", depth}, {"mesh_size", mesh}, {"mesh_order", 2}}));
            materials.push_back(make("material", "density", "SIMP_BSPFieldMaterials",
                                     {{"part_name", "body"},
                                      {"elementname", "C3D8"},
                                      {"mumax", mu},
                                      {"kappamax", kappa},
                                      {"bounding_box", Json{0., length, 0., height, 0., depth}},
                                      {"simp_field_resolution", std::min(mesh, std::min({length, height, depth}) * .5)},
                                      {"initial_ratio", std::log(ratio / (1. - ratio))}}));
        }
        else
        {
            auto body = make("part", "body", "BoundaryPart", {{"fea_seed_size", mesh}, {"mesh_order", 2}});
            auto &children = body.at("children");
            double seed = length / 12.;
            for (const auto &c : cavities)
            {
                seed = std::min(seed, c.radius * .5);
            }
            children.push_back(make("surface", {}, "bsp_cylinder",
                                    {{"r0", radius},
                                     {"length", length},
                                     {"seed_size", seed},
                                     {"is_updatable", options.value("optimize_outer", true)}}));
            int i = 0;
            for (const auto &c : cavities)
            {
                Json geometry{{"r0", c.radius},
                              {"seed_size", seed},
                              {"init_location", Json{c.x, c.y, c.z + (c.sphere ? c.length * .5 : 0.)}}};
                if (!c.sphere)
                {
                    geometry["length"] = c.length;
                }
                children.push_back(make("surface", {}, c.sphere ? "cpgeo_sphere" : "bsp_cylinder", geometry));
                std::string suffix = std::to_string(++i);
                load("Pressure", "pressure_" + suffix,
                     {{"instance_name", "body-1"}, {"surface_name", "surface_" + suffix + "_All"}});
            }
            parts.push_back(body);
            material("body");
        }
        auto update = updater(simp ? materials.front() : parts.front());
        for (auto &penalty : update.at("constraints"))
        {
            auto &p = penalty.at("params");
            const auto &type = penalty.at("type");
            if (type == "MinValue")
            {
                p["xmin"] = -15.;
            }
            if (type == "MaxValue")
            {
                p["xmax"] = 15.;
            }
            if (type == "VolFrac")
            {
                p.update(
                    Json{{"volfrac_min", ratio}, {"volfrac_max", ratio}, {"elementname", "C3D8"}, {"penalty", 1e6}});
            }
            if (type == "Distance")
            {
                const auto n = cavities.size() + 1;
                p["min_distance"] = Json(n, Json(n, wall));
            }
            if (type == "Cylinder")
            {
                p.update(Json{{"radius", radius}, {"height", length}, {"bottom", 0.}});
            }
        }
        load("BoundaryCondition", "base_fixed",
             {{"instance_name", "body-1"}, {"set_nodes_name", simp ? "nodes_xmin" : "surface_0_Bottom"}});
        load("ReferencePoint", "RP_tip",
             {{"rp_location", simp ? Json{length, height * .5, depth * .5} : Json{0., 0., length}}});
        load("Couple", "tip_coupling",
             {{"instance_name", "body-1"},
              {"set_nodes_name", simp ? "nodes_xmax" : "surface_0_Head"},
              {"rp_name", "RP_tip"}});
        if (simp)
        {
            load("ConcentratedForce", "tip_force", {{"rp_name", "RP_tip"}});
        }

        auto terms = Json::array(), metrics = Json::array();
        auto steps = Json::object();
        bool contact = false, positive = false;
        for (int g = 0; g < goals.size(); ++g)
        {
            const auto &goal = goals.at(g);
            const auto kind = text(goal, "kind");
            const double weight = goal.value("weight", 1.);
            positive |= weight > 0;
            if (kind.starts_with("workspace_"))
            {
                auto inputs = Json::array();
                const auto &channels = goal.at("workspace_channels");
                if (channels.size() != (kind == "workspace_plane" ? 2 : 3))
                {
                    throw std::invalid_argument(chinese ? "工作空间的输入通道数量有误。"
                                                        : "Check the number of workspace channels.");
                }
                std::set<int> seen;
                for (const auto &id : channels)
                {
                    const int channel = pressure_channel(id, chinese);
                    auto entries = Json::array();
                    for (int i = 0; i < cavities.size(); ++i)
                    {
                        if (cavities.at(i).channel == channel)
                        {
                            const auto name = "pressure_" + std::to_string(i + 1);
                            entries.push_back(Json{name, 0});
                        }
                    }
                    if (entries.empty() || seen.contains(channel))
                    {
                        throw std::invalid_argument(chinese ? "请选择不同的有效压力通道。"
                                                            : "Select distinct valid pressure channels.");
                    }
                    seen.insert(channel);
                    inputs.push_back(
                        Json{{"parameters", entries}, {"upper", goal.value("workspace_pressure_kpa", 0.) / 1000.}});
                }
                const int power = kind == "workspace_rotation" ? 0 : kind == "workspace_space" ? 3 : 2;
                terms.push_back(Json{{"type", "workspace"},
                                     {"kind", kind},
                                     {"name", "workspace_" + std::to_string(g + 1)},
                                     {"reference_point_name", "RP_tip"},
                                     {"gauss_order", goal.at("gauss_order")},
                                     {"inputs", inputs},
                                     {"normalization", std::pow(length, power)},
                                     {"weight", weight}});
                continue;
            }
            auto values = Json::object();
            if (simp)
            {
                values["tip_force"] = Json{0., 0., -goal.value("force_n", 0.)};
            }
            else
            {
                for (int i = 0; i < cavities.size(); ++i)
                {
                    values["pressure_" + std::to_string(i + 1)] =
                        Json{goal.at("pressures_kpa").value(std::to_string(cavities.at(i).channel), 0.) / 1000.};
                }
            }
            std::string step;
            for (const auto &[id, amplitudes] : steps.items())
            {
                if (amplitudes == values)
                {
                    step = id;
                }
            }
            if (step.empty())
            {
                step = "load_case_" + std::to_string(steps.size() + 1);
                steps[step] = values;
            }
            double target = goal.value("target", 0.);
            if (kind != "stiffness" && target <= 0.)
            {
                throw std::invalid_argument(chinese ? "目标值须为正。" : "Target values must be positive.");
            }
            auto displacement = [&](const std::string &component, double value, double factor, bool metric)
            {
                Json term{{"type", "displacement"},
                          {"step_name", step},
                          {"reference_point_name", "RP_tip"},
                          {"component", component}};
                if (metric)
                {
                    metrics.push_back(term);
                }
                term["direction"] = kind == "stiffness" ? "maximize" : "target";
                term["target"] = value;
                term["weight"] = factor;
                terms.push_back(term);
            };
            if (kind == "contact")
            {
                contact = true;
                terms.push_back(Json{{"type", "contact"},
                                     {"step_name", step},
                                     {"target", target},
                                     {"weight", weight / (target * target)}});
                displacement("ux", 4 * wall, .1 * weight / (16. * wall * wall), false);
            }
            else if (kind == "stiffness")
            {
                displacement("uz", 0., weight / length, true);
            }
            else
            {
                if (!simp && (kind == "bend" || kind == "twist"))
                {
                    target *= std::numbers::pi / 180.;
                }
                const auto scale = weight / (target * target);
                if (kind == "extend")
                {
                    displacement("ux", 0., scale, false);
                    displacement("uy", 0., scale, false);
                }
                displacement(simp || kind == "extend" ? "uz"
                             : kind == "bend"         ? "ux"
                                                      : "rz",
                             simp ? -target : target, scale, true);
            }
        }
        if (!positive)
        {
            throw std::invalid_argument(chinese ? "至少一个目标权重须为正。"
                                                : "At least one objective needs a positive weight.");
        }
        if (contact)
        {
            auto obstacle = make("part", "object", "CADPart", {{"mesh_size", mesh}});
            auto &children = obstacle.at("children");
            children.push_back(make("cad_operation", "object-cylinder", "Cylinder",
                                    {{"x", 2 * radius + wall},
                                     {"y", -radius},
                                     {"z", .7 * length},
                                     {"dy", 2 * radius},
                                     {"radius", radius}}));
            parts.push_back(obstacle);
            material("object");
            load("BoundaryCondition", "object_fixed", {{"instance_name", "object-1"}, {"set_nodes_name", "all"}});
            load("Contact", "object_contact",
                 {{"instance_name1", "body-1"},
                  {"surface_name1", "surface_0_All"},
                  {"instance_name2", "object-1"},
                  {"surface_name2", "extern"},
                  {"penalty_threshold_h", std::min(wall * .5, mesh)}});
        }
        auto result = blank(label);
        result["result_folder"] = folder;
        result["quickstart"] = options;
        result.at(module(result, "geometry"))["children"] = std::move(parts);
        result.at(module(result, "loads"))["children"] = std::move(loads);
        result.at(module(result, "materials"))["children"] = std::move(materials);
        result.at(module(result, "steps"))["params"]["step_values"] = std::move(steps);
        result.at(module(result, "updater"))["params"][simp ? "materials" : "geometry"].push_back(std::move(update));
        const auto objective = module(result, "objective") / "params";
        result.at(objective) = {{"objective_terms", terms}, {"metrics_terms", metrics}};
        const auto path = objective / "objective_terms";
        for (int i = 0; i < terms.size(); ++i)
        {
            if (terms.at(i)["type"] == "workspace")
            {
                workspace_cases(result, path / i);
            }
        }
        if (contact)
        {
            auto params = contact_objective(result.at(path));
            params["metrics_terms"] = metrics;
            result.at(objective) = std::move(params);
        }
        return result;
    }
}
