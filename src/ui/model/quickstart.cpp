#include "quickstart.h"
#include "definition.h"

#include <QJsonDocument>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace morphopt::ui::definition
{
    QList<Cavity> layout(const QJsonObject &options, bool chinese)
    {
        const auto layers = options["layers"].toArray();
        const double wall = options["wall"].toDouble(), radius = options["radius"].toDouble();
        QList<Cavity> cavities;
        double bottom = 0.;
        if (layers.empty() || layers.size() > 8 || wall <= 0 || radius <= 0)
        {
            throw std::invalid_argument(chinese ? "请设置正的半径和壁厚，并定义 1 至 8 层腔体。"
                                                : "Set a positive radius, wall and 1–8 layers.");
        }
        for (int i = 0; i < layers.size(); ++i)
        {
            const auto layer = layers.at(i);
            const auto channels = layer["pressure_channels"].toArray();
            const int count = layer["chambers"].toInt();
            const bool ring = layer["arrangement"] == "ring", sphere = layer["shape"] == "sphere";
            const double length = layer["length"].toDouble(), r = layer["radius"].toDouble(),
                         d = layer["center_radius"].toDouble(),
                         phase = layer["phase_degrees"].toDouble() * std::numbers::pi / 180.;
            auto invalid = [&](const char *en, const char *zh)
            {
                throw std::invalid_argument(
                    (QString(chinese ? "第 %1 层 · " : "Layer %1 · ").arg(i + 1) + (chinese ? zh : en)).toStdString());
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
                if (channels.at(j).toInt() < 1)
                {
                    invalid("Channel numbers start at 1.", "通道编号从 1 开始。");
                }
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
                cavities.append(Cavity{i, channels.at(j).toInt(), x, y, bottom + wall, r, length - 2 * wall, sphere});
            }
            bottom += length;
        }
        return cavities;
    }

    // A contact-force objective needs access to the differentiable TorchFEA state.
    // Preserve mixed objectives by emitting one ordinary Python variable per term.
    static QJsonObject contactObjective(const QJsonArray &terms)
    {
        QJsonObject variables;
        QStringList expression;
        for (const QJsonValue term : terms)
        {
            QString source = "import torch\n\ndef evaluate(states):\n";
            const auto weight = QString::number(term["weight"].toDouble(), 'g', 17);
            QJsonArray loads, steps;
            if (term["type"] == "workspace")
            {
                steps = term["case_names"].toArray();
                const auto kind = term["kind"].toString();
                const auto axes = kind == "workspace_plane"      ? "[0,2]"
                                  : kind == "workspace_rotation" ? "[3,4,5]"
                                  : kind == "workspace_pose"     ? "[0,2,4]"
                                                                 : "[0,1,2]";
                QJsonArray groups;
                for (const QJsonValue input : term["inputs"].toArray())
                {
                    groups.append(input["parameters"]);
                    for (const auto pair : input["parameters"].toArray())
                    {
                        loads.append(pair);
                    }
                }
                const double half = term["inputs"][0]["upper"].toDouble() * .5;
                auto literal = [](const QJsonArray &v)
                { return QString::fromUtf8(QJsonDocument(v).toJson(QJsonDocument::Compact)); };
                source +=
                    QString(R"(    from itertools import product
    from numpy.polynomial.legendre import leggauss
    axes = %1
    groups = %2
    cases = iter(%3)
    dim = len(axes)
    weights = leggauss(%4)[1] * %5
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
    return -%6 * abs(integral) / %7
)")
                        .arg(axes, literal(groups), literal(steps), QString::number(term["gauss_order"].toInt()),
                             QString::number(half, 'g', 17), weight,
                             QString::number(term["normalization"].toDouble() * (kind == "workspace_plane"      ? 2.
                                                                                 : kind == "workspace_rotation" ? 24.
                                                                                                                : 3.),
                                             'g', 17));
            }
            else
            {
                const auto step = term["step_name"].toString();
                steps.append(step);
                source += "    state = states['" + step + "']\n    assembly = state.apply()\n";
                if (term["type"] == "contact")
                {
                    source += "    force = assembly.assemble_rgc_force(state.gc)\n    start, end = "
                              "assembly.get_rgc_slice('object-1')\n    response = force[start:end].reshape(-1, 3)[:, "
                              "0].sum().abs()\n";
                }
                else
                {
                    const auto index = displacementComponents.indexOf(term["component"].toString());
                    source += "    start, _ = assembly.get_rgc_slice('RP_tip')\n    response = "
                              "assembly.gc_to_rgc(state.gc)[start + " +
                              QString::number(index) + "]\n";
                }
                source += "    return " + weight + " * (response - " +
                          QString::number(term["target"].toDouble(), 'g', 17) + ").square()\n";
            }
            auto key = "loss_" + QString::number(expression.size());
            expression << key;
            variables[key] = QJsonObject{
                {"type", "python"}, {"steps", steps}, {"loads", loads}, {"function", "evaluate"}, {"source", source}};
        }
        return {{"objective_function", QJsonObject{{"variables", variables}, {"expression", expression.join(" + ")}}}};
    }

    QJsonObject quickDocument(const QJsonObject &options, bool chinese)
    {
        const auto label = options["label"].toString().trimmed(),
                   folder = options["result_folder"].toString().trimmed();
        if (label.isEmpty() || folder.isEmpty())
        {
            throw std::invalid_argument(chinese ? "请输入名称和结果目录。" : "Enter a name and output folder.");
        }
        const bool simp = options["method"] == "simp";
        const auto goals = options["objectives"].toArray();
        const double wall = options["wall"].toDouble(), radius = options["radius"].toDouble(),
                     mesh = options["mesh_size"].toDouble(), mu = options["mu"].toDouble(),
                     kappa = options["kappa"].toDouble(), height = options["height"].toDouble(),
                     depth = options["depth"].toDouble(), ratio = options["volume_fraction"].toDouble();
        if (mesh <= 0 || mu <= 0 || kappa <= 0)
        {
            throw std::invalid_argument(chinese ? "网格尺寸和材料参数须为正。"
                                                : "Mesh size and material parameters must be positive.");
        }
        const auto cavities = simp ? QList<Cavity>{} : layout(options, chinese);
        const double length = simp ? options["length"].toDouble() : cavities.last().z + cavities.last().length + wall;
        if (simp && (ratio <= 0 || ratio >= 1 || length <= 0 || height <= 0 || depth <= 0 ||
                     std::ceil(length / mesh) * std::ceil(height / mesh) * std::ceil(depth / mesh) > 100000))
        {
            throw std::invalid_argument(
                chinese ? "请检查体积分数、尺寸与网格密度（最多 100000 个单元）。"
                        : "Check volume fraction, size and mesh density (100000 elements maximum).");
        }
        auto make = [](const QString &family, const QString &name, const QString &type, const QJsonObject &values)
        {
            auto entry = node(family, name, type);
            auto params = entry.value("params").toObject();
            for (const auto &key : values.keys())
            {
                params[key] = values[key];
            }
            entry["params"] = params;
            return entry;
        };
        QJsonArray parts, loads, materials;
        auto load = [&](const QString &type, const QString &name, const QJsonObject &params)
        { loads.append(make("fea_component", name, type, params)); };
        const auto material = [&](const QString &name)
        {
            materials.append(make("material", name + "_material", "HomogeneousMaterial",
                                  {{"part_name", name}, {"mu", mu}, {"kappa", kappa}}));
        };
        auto penalty = [](const QString &type, QJsonObject params = QJsonObject{})
        {
            auto values = defaults("penalty_term", type);
            for (const auto &key : params.keys())
            {
                values[key] = params[key];
            }
            return QJsonObject{{"type", type}, {"params", values}};
        };
        QJsonObject updater{{"geometry", QJsonArray{}}, {"materials", QJsonArray{}}};
        QJsonArray constraints;
        QJsonObject update{{"max_step_iter", 50}, {"max_step_length", simp ? 1. : .5}};
        const auto strategy = simp ? "FixedUpdate" : "AdaptiveShapeUpdate";
        update["update_strategy"] = QJsonObject{{"type", strategy}, {"params", defaults("strategy", strategy)}};
        update["objective_functions"] =
            QJsonArray{QJsonObject{{"type", simp ? "Sensitivity" : "ShapeDerivative"}, {"params", QJsonObject{}}}};
        if (simp)
        {
            parts.append(make(
                "part", "body", "BoxPart",
                {{"length", length}, {"height", height}, {"depth", depth}, {"mesh_size", mesh}, {"mesh_order", 2}}));
            materials.append(make("material", "density", "SIMP_BSPFieldMaterials",
                                  {{"part_name", "body"},
                                   {"elementname", "C3D8"},
                                   {"mumax", mu},
                                   {"kappamax", kappa},
                                   {"bounding_box", QJsonArray{0., length, 0., height, 0., depth}},
                                   {"simp_field_resolution", std::min(mesh, std::min({length, height, depth}) * .5)},
                                   {"initial_ratio", std::log(ratio / (1. - ratio))}}));
            update["material_name"] = "density";
            update["if_update"] = true;
            constraints = {
                penalty("MinValue", {{"xmin", -15.}}), penalty("MaxValue", {{"xmax", 15.}}),
                penalty("VolFrac",
                        {{"volfrac_min", ratio}, {"volfrac_max", ratio}, {"elementname", "C3D8"}, {"penalty", 1e6}})};
        }
        else
        {
            auto body = make("part", "body", "BoundaryPart", {{"fea_seed_size", mesh}, {"mesh_order", 2}});
            auto children = body.value("children").toArray();
            double seed = length / 12.;
            for (const auto &c : cavities)
            {
                seed = std::min(seed, c.radius * .5);
            }
            children.append(make("surface", {}, "bsp_cylinder",
                                 {{"r0", radius},
                                  {"length", length},
                                  {"seed_size", seed},
                                  {"is_updatable", options["optimize_outer"].toBool(true)}}));
            int i = 0;
            for (const auto &c : cavities)
            {
                QJsonObject geometry{{"r0", c.radius},
                                     {"seed_size", seed},
                                     {"init_location", QJsonArray{c.x, c.y, c.z + (c.sphere ? c.length * .5 : 0.)}}};
                if (!c.sphere)
                {
                    geometry["length"] = c.length;
                }
                children.append(make("surface", {}, c.sphere ? "cpgeo_sphere" : "bsp_cylinder", geometry));
                QString suffix = QString::number(++i);
                load("Pressure", "pressure_" + suffix,
                     {{"instance_name", "body-1"}, {"surface_name", "surface_" + suffix + "_All"}});
            }
            body["children"] = children;
            parts.append(body);
            material("body");
            QJsonArray row, matrix;
            for (int i = 0; i <= cavities.size(); ++i)
            {
                row.append(wall);
            }
            for (int i = 0; i <= cavities.size(); ++i)
            {
                matrix.append(row);
            }
            update["part_name"] = "body";
            update["symmetry_constraints"] = QJsonArray{};
            constraints = {penalty("Fairness"), penalty("Distance", {{"min_distance", matrix}}),
                           penalty("Cylinder", {{"radius", radius}, {"height", length}, {"bottom", 0.}})};
        }
        update["constraints"] = constraints;
        updater[simp ? "materials" : "geometry"] = QJsonArray{update};
        load("BoundaryCondition", "base_fixed",
             {{"instance_name", "body-1"}, {"set_nodes_name", simp ? "nodes_xmin" : "surface_0_Bottom"}});
        load("ReferencePoint", "RP_tip",
             {{"rp_location", simp ? QJsonArray{length, height * .5, depth * .5} : QJsonArray{0., 0., length}}});
        load("Couple", "tip_coupling",
             {{"instance_name", "body-1"},
              {"set_nodes_name", simp ? "nodes_xmax" : "surface_0_Head"},
              {"rp_name", "RP_tip"}});
        if (simp)
        {
            load("ConcentratedForce", "tip_force", {{"rp_name", "RP_tip"}});
        }

        QJsonArray terms, metrics, needed;
        QJsonObject steps;
        bool contact = false, positive = false;
        for (int g = 0; g < goals.size(); ++g)
        {
            const auto goal = goals.at(g);
            const auto kind = goal["kind"].toString();
            const double weight = goal["weight"].toDouble(1.);
            positive |= weight > 0;
            if (kind.startsWith("workspace_"))
            {
                QJsonArray inputs;
                const auto channels = goal["workspace_channels"].toArray();
                if (channels.size() != (kind == "workspace_plane" ? 2 : 3))
                {
                    throw std::invalid_argument(chinese ? "工作空间的输入通道数量有误。"
                                                        : "Check the number of workspace channels.");
                }
                QSet<int> seen;
                for (const auto channel : channels)
                {
                    QJsonArray entries;
                    for (int i = 0; i < cavities.size(); ++i)
                    {
                        if (cavities.at(i).channel == channel.toInt())
                        {
                            const auto name = "pressure_" + QString::number(i + 1);
                            entries.append(QJsonArray{name, 0});
                            if (!needed.contains(name))
                            {
                                needed.append(name);
                            }
                        }
                    }
                    if (entries.empty() || seen.contains(channel.toInt()))
                    {
                        throw std::invalid_argument(chinese ? "请选择不同的有效压力通道。"
                                                            : "Select distinct valid pressure channels.");
                    }
                    seen.insert(channel.toInt());
                    inputs.append(QJsonObject{{"parameters", entries},
                                              {"upper", goal["workspace_pressure_kpa"].toDouble() / 1000.}});
                }
                const int power = kind == "workspace_rotation" ? 0 : kind == "workspace_space" ? 3 : 2;
                terms.append(QJsonObject{{"type", "workspace"},
                                         {"kind", kind},
                                         {"name", "workspace_" + QString::number(g + 1)},
                                         {"reference_point_name", "RP_tip"},
                                         {"gauss_order", goal["gauss_order"]},
                                         {"inputs", inputs},
                                         {"normalization", std::pow(length, power)},
                                         {"weight", weight}});
                continue;
            }
            QJsonObject values;
            if (simp)
            {
                values["tip_force"] = QJsonArray{0., 0., -goal["force_n"].toDouble()};
            }
            else
            {
                for (int i = 0; i < cavities.size(); ++i)
                {
                    values["pressure_" + QString::number(i + 1)] =
                        QJsonArray{goal["pressures_kpa"][QString::number(cavities.at(i).channel)].toDouble() / 1000.};
                }
            }
            QString step;
            for (const auto &id : steps.keys())
            {
                if (steps.value(id) == values)
                {
                    step = id;
                }
            }
            if (step.isEmpty())
            {
                step = "load_case_" + QString::number(steps.size() + 1);
                steps[step] = values;
            }
            double target = goal["target"].toDouble();
            if (kind != "stiffness" && target <= 0.)
            {
                throw std::invalid_argument(chinese ? "目标值须为正。" : "Target values must be positive.");
            }
            auto displacement = [&](const QString &component, double value, double factor, bool metric)
            {
                QJsonObject term{{"type", "displacement"},
                                 {"step_name", step},
                                 {"reference_point_name", "RP_tip"},
                                 {"component", component}};
                if (metric)
                {
                    metrics.append(term);
                }
                term["direction"] = kind == "stiffness" ? "maximize" : "target";
                term["target"] = value;
                term["weight"] = factor;
                terms.append(term);
            };
            if (kind == "contact")
            {
                contact = true;
                terms.append(QJsonObject{{"type", "contact"},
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
            auto children = obstacle.value("children").toArray();
            children.append(make("cad_operation", "object-cylinder", "Cylinder",
                                 {{"x", 2 * radius + wall},
                                  {"y", -radius},
                                  {"z", .7 * length},
                                  {"dy", 2 * radius},
                                  {"radius", radius}}));
            obstacle["children"] = children;
            parts.append(obstacle);
            material("object");
            load("BoundaryCondition", "object_fixed", {{"instance_name", "object-1"}, {"set_nodes_name", "all"}});
            load("Contact", "object_contact",
                 {{"instance_name1", "body-1"},
                  {"surface_name1", "surface_0_All"},
                  {"instance_name2", "object-1"},
                  {"surface_name2", "extern"},
                  {"penalty_threshold_h", std::min(wall * .5, mesh)}});
        }
        auto sectionWith = [](const QString &kind, const QString &title, const QJsonObject &params,
                              const QJsonArray &children = QJsonArray{})
        {
            auto s = node(kind, title);
            s["params"] = params;
            s["children"] = children;
            return s;
        };
        auto root = node("problem", label);
        root["children"] = QJsonArray{
            sectionWith("geometry", "Geometry", {}, parts),
            sectionWith("loads", "Loads", {}, loads),
            sectionWith("steps", "Load steps", {{"step_values", steps}}),
            sectionWith("materials", "Materials", {}, materials),
            sectionWith("objective", "Objective Function",
                        {{"objective_terms", terms}, {"metrics_terms", metrics}, {"jacobian_needed", needed}}),
            node("solver", "Solver"),
            sectionWith("updater", "Updater", updater)};
        QJsonObject result{{"label", label}, {"result_folder", folder}, {"quickstart", options}, {"root", root}};
        const auto objective = section(result, "objective") + "/params";
        const auto path = objective + "/objective_terms";
        for (int i = 0; i < terms.size(); ++i)
        {
            if (terms.at(i)["type"] == "workspace")
            {
                result = generateCases(result, child(path, QString::number(i)));
            }
        }
        if (contact)
        {
            auto params = contactObjective(get(result, path).toArray());
            params["metrics_terms"] = metrics;
            result = put(result, objective, params);
        }
        return result;
    }
}
