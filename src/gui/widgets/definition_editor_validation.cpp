#include "definition_editor.h"
#include "../model/definition.h"
#include "../model/initial_design.h"
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTreeWidget>
#include <cmath>
#include <numbers>

namespace morphopt::gui
{
    using namespace definition;
    void DefinitionEditor::updateIssues()
    {
        QHash<QString, QStringList> issues;
        for (const auto &[path, text] : diagnostics())
        {
            issues[path] << text;
        }
        QHash<QTreeWidgetItem *, QStringList> messages;
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        {
            const auto path = (*it)->data(0, Qt::UserRole).toString();
            if (!issues.contains(path))
            {
                continue;
            }
            for (auto *entry = *it; entry; entry = entry->parent())
            {
                messages[entry] << issues.value(path);
            }
        }
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        {
            const auto details = messages.value(*it);
            (*it)->setData(0, Qt::UserRole + 2, !details.isEmpty());
            (*it)->setToolTip(0, details.isEmpty() ? (*it)->text(0) : (*it)->text(0) + "\n" + details.join('\n'));
        }
    }

    QStringList DefinitionEditor::issues() const
    {
        QStringList errors;
        for (const auto &entry : diagnostics())
        {
            errors << entry.second;
        }
        return errors;
    }

    QList<QPair<QString, QString>> DefinitionEditor::diagnostics() const
    {
        auto errors = m_invalidInputs.values();
        if (m_document.value("label").toString().trimmed().isEmpty())
        {
            errors.append({"/root", t("Empty task label", "任务名称为空")});
        }
        if (names(m_document, "part").isEmpty())
        {
            errors.append({section(m_document, "geometry"), t("Add a part", "请添加部件")});
        }
        if (names(m_document, "case").isEmpty())
        {
            errors.append({section(m_document, "steps"), t("Add a load case", "请添加载荷工况")});
        }
        if (names(m_document, "material").isEmpty())
        {
            errors.append({section(m_document, "materials"), t("Add a material", "请添加材料")});
        }
        const auto updaters = get(m_document, section(m_document, "updater") + "/params");
        if (updaters["geometry"].toArray().isEmpty() && updaters["materials"].toArray().isEmpty())
        {
            errors.append({section(m_document, "updater"), t("Add an updater", "请添加子优化器")});
        }
        const auto objective = get(m_document, section(m_document, "objective") + "/params");
        if (objective["objective_function"]["variables"].toObject().isEmpty() &&
            objective["objective_terms"].toArray().isEmpty())
        {
            errors.append({section(m_document, "objective"), t("Add an objective", "请添加目标函数")});
        }
        const auto objectivePath = section(m_document, "objective");
        const auto cases = get(m_document, section(m_document, "steps") + "/params/step_values").toObject();
        const auto channels = amplitudes(m_document);
        const auto invalid = [&](const QString &path, const QString &field)
        { errors.append({path, t("Invalid value · ", "参数无效 · ") + field}); };
        for (const auto &id : cases.keys())
        {
            const auto owner = child(section(m_document, "steps") + "/params/step_values", id);
            const auto values = cases[id].toObject();
            if (id.trimmed().isEmpty())
            {
                invalid(owner, "name");
            }
            for (const auto &key : values.keys())
            {
                const auto amplitudes = values[key].toArray();
                if (!channels.contains(key) || amplitudes.size() != channels[key].toArray().size())
                {
                    invalid(owner, key);
                    continue;
                }
                for (const QJsonValue item : amplitudes)
                {
                    if (!item.isDouble())
                    {
                        invalid(owner, key);
                        break;
                    }
                }
                if (names(m_document, "SingleDoFJoint").contains(key) ||
                    names(m_document, "SphericalJoint").contains(key))
                {
                    if (amplitudes.at(0).toDouble() <= 0)
                    {
                        invalid(owner, key + " stiffness");
                    }
                    if (amplitudes.size() > 4 && std::all_of(amplitudes.begin() + 4, amplitudes.end(),
                                                             [](QJsonValue v) { return v.toDouble() == 0; }))
                    {
                        invalid(owner, key + " direction");
                    }
                }
            }
        }
        QSet<QString> assigned;
        const auto solverPath = section(m_document, "solver");
        for (const QJsonValue group : get(m_document, solverPath + "/params/task_step_list").toArray())
        {
            if (!group.isArray())
            {
                invalid(solverPath, "task_step_list");
            }
            for (const QJsonValue entry : group.toArray())
            {
                const auto id = entry.toString();
                if (!cases.contains(id) || assigned.contains(id))
                {
                    invalid(solverPath, "task_step_list · " + id);
                }
                assigned.insert(id);
            }
        }
        const auto points = names(m_document, "ReferencePoint");
        const auto checkDisplacement = [&](const QJsonValue &term, const QString &path, bool variable)
        {
            if (!points.contains(term[variable ? "reference_point" : "reference_point_name"].toString()))
            {
                errors.append({path, t("Select a reference point", "请选择参考点")});
            }
            if (!cases.contains(term[variable ? "step" : "step_name"].toString()))
            {
                errors.append({path, t("Select a load case", "请选择载荷工况")});
            }
            if (!displacementComponents.contains(term["component"].toString()))
            {
                errors.append({path, t("Select a displacement or rotation component", "请选择位移或转角分量")});
            }
        };
        for (const QString group : {"objective_terms", "metrics_terms"})
        {
            const auto terms = objective[group].toArray();
            for (int i = 0; i < terms.size(); ++i)
            {
                const auto type = terms.at(i)["type"];
                const auto path = objectivePath + "/params/" + group + "/" + QString::number(i);
                if (type == "displacement")
                {
                    checkDisplacement(terms.at(i), path, false);
                }
                else if (type == "custom" || type == "custom_loss")
                {
                    errors.append({path,
                                   termTitle(type.toString(), group == "metrics_terms") +
                                       t(" · Copy the calculation into a Python callback, then remove this entry.",
                                         " · 请将计算迁移到 Python 脚本回调，再删除此项。")});
                }
            }
        }
        const auto function = objective["objective_function"];
        const auto keys = objectiveNames(objective);
        const auto vars = function["variables"].toObject();
        if (!keys.isEmpty())
        {
            const auto expression = function["expression"].toString(keys.join(" + "));
            static const QRegularExpression identifier(R"(^[A-Za-z_]\w*$)");
            const auto terms = objectiveMetrics(expression, keys);
            if (terms.isEmpty())
            {
                errors.append(
                    {objectivePath,
                     t("Check the expression syntax and include every variable. Sum all restores the default.",
                       "请检查表达式语法，并至少引用每个变量一次。点击“全部相加”可恢复默认表达式。")});
            }
            QSet<QString> names;
            for (int i = 0; i < terms.size(); ++i)
            {
                names.insert("objective_" + QString::number(i));
            }
            int index = 0;
            for (const QJsonValue metric : objective["metrics_terms"].toArray())
            {
                const auto id = QString::number(index++);
                auto name = metric["name"].toString();
                if (name.isEmpty())
                {
                    name = id;
                }
                if (names.contains(name))
                {
                    errors.append({objectivePath + "/params/metrics_terms/" + id,
                                   t("Duplicate metric name · ", "指标名称重复 · ") + name});
                }
                names.insert(name);
            }
            for (const auto &key : vars.keys())
            {
                const auto variable = vars[key].toObject();
                if (variable["type"] == "displacement")
                {
                    checkDisplacement(variable, child(objectivePath + "/params/objective_function/variables", key), true);
                    continue;
                }
                if (variable["type"] != "python")
                {
                    invalid(objectivePath, key + ".type");
                    continue;
                }
                const auto callback = variable["function"].toString();
                if (!identifier.match(callback).hasMatch())
                {
                    invalid(objectivePath, key + ".function");
                }
                if (variable.contains("source") == variable.contains("file"))
                {
                    invalid(objectivePath, key + ".file / source");
                }
                else if (variable.contains("source"))
                {
                    const auto error = inspectCallback(variable["source"].toString(), callback).error;
                    if (!error.isEmpty())
                    {
                        invalid(objectivePath, key + " · " + error);
                    }
                }
                QSet<QString> seen;
                for (const QJsonValue id : variable["steps"].toArray())
                {
                    if (!cases.contains(id.toString()) || seen.contains(id.toString()))
                    {
                        invalid(objectivePath, key + ".steps · " + id.toString());
                    }
                    seen.insert(id.toString());
                }
                QJsonArray loads;
                for (const QJsonValue pair : variable["loads"].toArray())
                {
                    const int index = pair[1].toInt(-1);
                    if (pair.toArray().size() != 2 || index < 0 ||
                        index >= channels[pair[0].toString()].toArray().size() || loads.contains(pair))
                    {
                        invalid(objectivePath, key + ".loads");
                        break;
                    }
                    loads.append(pair);
                }
            }
        }
        if (!objective["objective_terms"].toArray().isEmpty())
        {
            bool positive = !vars.isEmpty();
            int i = 0;
            for (const QJsonValue term : objective["objective_terms"].toArray())
            {
                const auto path = objectivePath + "/params/objective_terms/" + QString::number(i++);
                const double weight = term["weight"].isUndefined() ? 1 : term["weight"].toDouble(-1);
                if (weight < 0)
                {
                    invalid(path, "weight");
                }
                positive = positive || weight > 0;
                if (term["type"] == "workspace")
                {
                    const auto issue = workspaceIssue(m_document, term, m_chinese);
                    if (!issue.isEmpty())
                    {
                        errors.append({path, issue});
                    }
                }
            }
            if (!positive)
            {
                invalid(objectivePath, "weight");
            }
        }
        for (const QString group : {"geometry", "materials"})
        {
            int i = 0;
            for (const QJsonValue cfg : updaters[group].toArray())
            {
                const auto owner = section(m_document, "updater") + "/params/" + group + "/" + QString::number(i++);
                const auto strategy = cfg["update_strategy"];
                const auto type = strategy["type"].toString("FixedUpdate");
                if (spec("strategy", type).isEmpty() || (group == "materials" && type != "FixedUpdate"))
                {
                    invalid(owner, "update_strategy");
                }
                if (cfg["max_step_iter"].toInt(50) < 1)
                {
                    invalid(owner, "max_step_iter");
                }
                if (cfg["max_step_length"].toDouble(.5) < 0)
                {
                    invalid(owner, "max_step_length");
                }
                if (type == "AdaptiveShapeUpdate")
                {
                    const auto params = strategy["params"];
                    const auto initial = params["initial_tolerance"].toDouble(.05);
                    const auto final = params["final_tolerance"].toDouble(0);
                    if (final < 0 || final > initial || initial >= 1. / 3)
                    {
                        invalid(owner, "0 ≤ final_tolerance ≤ initial_tolerance < 1/3");
                    }
                    if (params["weight_change_limit"].toDouble(10) <= 1)
                    {
                        invalid(owner, "weight_change_limit > 1");
                    }
                    for (const QString key : {"tightening_increment", "violation_tolerance"})
                    {
                        if (params[key].toDouble(1) <= 0)
                        {
                            invalid(owner, key + " > 0");
                        }
                    }
                }
                int j = 0;
                for (const QJsonValue rule : cfg["constraints"].toArray())
                {
                    const auto path = owner + "/constraints/" + QString::number(j++);
                    if (rule["type"] == "OffsetSurfaceMinThickness")
                    {
                        const auto distance = rule["params"]["min_distance"];
                        if (!distance.isNull() && !distance.isUndefined() && distance.toDouble() <= 0)
                        {
                            invalid(path, "min_distance > 0");
                        }
                    }
                    if (rule["type"] != "Fairness")
                    {
                        continue;
                    }
                    const auto limit = rule["params"]["max_curvature"].toDouble();
                    if (limit <= 0)
                    {
                        invalid(path, "max_curvature > 0");
                        continue;
                    }
                    int partIndex = 0;
                    for (const QJsonValue part :
                         get(m_document, section(m_document, "geometry") + "/children").toArray())
                    {
                        const auto partPath =
                            section(m_document, "geometry") + "/children/" + QString::number(partIndex++);
                        if (part["name"] != cfg["part_name"])
                        {
                            continue;
                        }
                        int surfaceIndex = 0;
                        for (const QJsonValue surface : part["children"].toArray())
                        {
                            const auto surfacePath = partPath + "/children/" + QString::number(surfaceIndex++);
                            const auto params = surface["params"];
                            const auto radius = params["r0"].toDouble();
                            if (surface["kind"] != "surface" || !params["is_updatable"].toBool() || radius <= 0)
                            {
                                continue;
                            }
                            const bool rounded = params["type"] == "cpgeo_cylinder" && !hasEndCaps(params.toObject());
                            const bool sphere = params["type"] == "cpgeo_sphere" ||
                                                (rounded && params["length"].toDouble() == 2 * radius);
                            const auto wavelength = params["perturbation_L"].toDouble();
                            double curvature = (sphere ? 2. : 1.) / (radius * radius);
                            if (!sphere && wavelength > 0)
                            {
                                const auto axial = radius * .04 * std::pow(2 * std::numbers::pi / wavelength, 2);
                                curvature = 1 / std::pow(radius * 1.04, 2) + axial * axial;
                            }
                            if (rounded)
                            {
                                curvature = std::max(curvature, 2. / (radius * radius));
                            }
                            if (curvature > limit * (1 + 1e-9))
                            {
                                const auto msg = t("Initial curvature exceeds the limit", "初始曲率超过上限") +
                                                 QString(" · %1 > %2").arg(curvature).arg(limit);
                                errors.append({path, msg});
                                errors.append({surfacePath, msg});
                            }
                        }
                    }
                }
            }
        }
        const auto geometry = section(m_document, "geometry") + "/children";
        const auto parts = get(m_document, geometry).toArray();
        QHash<QString, PartSets> setsByInstance;
        QHash<QString, QStringList> blocksByPart;
        for (int i = 0; i < parts.size(); ++i)
        {
            const auto part = parts.at(i).toObject();
            const auto type = typeName(part);
            const auto path = child(geometry, QString::number(i));
            const auto name = part["name"].toString();
            PartSets sets;
            // Imported meshes may declare additional sets. CAD face IDs become authoritative
            // only once the geometry worker has returned the actual face count.
            if (type != "INPPart" && (type != "CADPart" || m_faceCounts.contains(name)))
            {
                sets = partSets(part, m_base, m_faceCounts.value(name), updaters["geometry"].toArray());
            }
            if (type != "INPPart")
            {
                blocksByPart.insert(name, type == "CADPart" ? QStringList{"C3D4"} : sets.elements);
            }
            if (type == "CADPart")
            {
                const auto children = part["children"].toArray();
                QSet<QString> known, available;
                for (int j = 0; j < children.size(); ++j)
                {
                    const auto entry = children.at(j);
                    if (entry["kind"] != "cad_operation")
                    {
                        continue;
                    }
                    const auto target = path + "/children/" + QString::number(j);
                    const auto params = entry["params"];
                    const auto id = params["operation_id"].toString();
                    if (id.trimmed().isEmpty() || known.contains(id))
                    {
                        invalid(target, "operation_id · " + id);
                    }
                    for (const QJsonValue f : spec("cad_operation", typeName(entry.toObject()))["fields"].toArray())
                    {
                        const auto key = f["key"].toString();
                        if (key.endsWith("_id") && !available.remove(params[key].toString()))
                        {
                            errors.append({target, t("%1 · Select an unused earlier feature for %2",
                                                     "%1 · 请为%2选择前面尚未使用的特征")
                                                       .arg(id, label(f["label"]))});
                        }
                    }
                    known.insert(id);
                    available.insert(id);
                }
                if (known.isEmpty())
                {
                    errors.append({path, t("Add a CAD feature to %1", "请为 %1 添加 CAD 特征").arg(name)});
                }
            }
            if (type.endsWith("BoundaryPart"))
            {
                if (sets.surfaces.isEmpty())
                {
                    errors.append({path, t("Add an outer surface to %1", "请为 %1 添加外表面").arg(name)});
                }
                else if (type == "OffsetBoundaryPart" && sets.surfaces.size() == 1)
                {
                    errors.append({path, t("Add a cavity surface to %1", "请为 %1 添加内腔曲面").arg(name)});
                }
                else if (!sets.surfaces.contains(part["params"]["exterior_surface"].toString()))
                {
                    errors.append(
                        {path, t("Select a valid display surface for %1", "请为 %1 选择有效的显示表面集合").arg(name)});
                }
            }
            bool hasInstance = false;
            for (const QJsonValue entry : part["children"].toArray())
            {
                if (entry["kind"] == "instance" && !entry["name"].toString().isEmpty())
                {
                    setsByInstance.insert(entry["name"].toString(), sets);
                    hasInstance = true;
                }
            }
            if (!hasInstance)
            {
                errors.append({path, t("Add an instance to %1", "请为 %1 添加实例").arg(name)});
            }
        }
        const auto loadsPath = section(m_document, "loads") + "/children";
        const auto loads = get(m_document, loadsPath).toArray();
        for (int i = 0; i < loads.size(); ++i)
        {
            const auto load = loads.at(i).toObject();
            const auto path = child(loadsPath, QString::number(i));
            const auto params = load["params"];
            const auto name = load["name"].toString();
            const auto type = typeName(load);
            if ((type == "SingleDoFJoint" || type == "SphericalJoint") && !params["rp_name1"].toString().isEmpty() &&
                params["rp_name1"] == params["rp_name2"])
            {
                errors.append(
                    {path, t("%1 · Select two different reference points", "%1 · 请选择两个不同的参考点").arg(name)});
            }
            if (type == "PenaltyDoF")
            {
                const auto object = params["obj_name"].toString();
                const auto category = params["obj_type"].toString("auto");
                const bool point = category != "instance" && points.contains(object);
                const bool instance = category != "rp" && setsByInstance.contains(object);
                if (!point && !instance)
                {
                    errors.append({path, t("%1 · Select a constraint object", "%1 · 请选择约束对象").arg(name)});
                }
                const int dof = params["s"].toInt(-1);
                if (dof < 0 || (point && dof >= 6))
                {
                    invalid(path, name + " · s");
                }
            }
            for (const QJsonValue field : spec("fea_component", type)["fields"].toArray())
            {
                const auto key = field["key"].toString();
                if (field["type"] == "dofs")
                {
                    const int count = field["size"].toInt(6);
                    const auto dofs = params[key].isUndefined() ? field["default"].toArray() : params[key].toArray();
                    if (dofs.isEmpty() || std::any_of(dofs.begin(), dofs.end(), [count](QJsonValue dof)
                                                      { return dof.toInt(-1) < 0 || dof.toInt() >= count; }))
                    {
                        errors.append({path, name + " · " + label(field["help"])});
                    }
                }
                const auto instanceKey = instanceField(key);
                if (instanceKey.isEmpty())
                {
                    continue;
                }
                const auto instance = params[instanceKey].toString();
                const auto sets = setsByInstance.constFind(instance);
                const auto value = params[key].toString();
                const auto caption = label(field["label"]);
                if (sets == setsByInstance.cend())
                {
                    errors.append(
                        {path, t("%1 · Select the instance for %2", "%1 · 请先选择%2对应的实例").arg(name, caption)});
                }
                else if (value.trimmed().isEmpty())
                {
                    errors.append(
                        {path, t("%1 · Select %2 on %3", "%1 · 请选择实例 %3 上的%2").arg(name, caption, instance)});
                }
                else if (!sets->name.isEmpty() && !sets->forField(key).contains(value))
                {
                    errors.append({path, t("%1 · %2 does not exist on %3. Select %4 again.",
                                           "%1 · 实例 %3 上不存在 %2，请重新选择%4。")
                                             .arg(name, value, instance, caption)});
                }
            }
        }
        const auto visit = [&](const auto &self, const QJsonValue &v, const QString &path, QString owner) -> void
        {
            if (v.isArray())
            {
                int i = 0;
                for (const QJsonValue member : v.toArray())
                {
                    self(self, member, child(path, QString::number(i++)), owner);
                }
                return;
            }
            if (!v.isObject())
            {
                return;
            }
            const auto obj = v.toObject();
            if (obj.contains("kind") && obj.contains("params"))
            {
                owner = path;
                const auto params = obj["params"].toObject();
                const auto kind = obj["kind"].toString();
                if (params["type"] == "cpgeo_cylinder" && !hasEndCaps(params) &&
                    params["length"].toDouble() < 2 * params["r0"].toDouble())
                {
                    errors.append({owner, t("Free ends require a total length at least equal to the diameter. "
                                            "Increase the length or reduce the radius.",
                                            "自由端盖圆柱的总长须大于或等于直径。请增大长度或减小半径。")});
                }
                if (kind == "material")
                {
                    const auto block = params["elementname"].toString();
                    const auto part = params["part_name"].toString();
                    if (!block.isEmpty() && blocksByPart.contains(part) && !blocksByPart.value(part).contains(block))
                    {
                        errors.append({owner, t("%1 · Select an element block on %2", "%1 · 请选择部件 %2 上的单元集")
                                                  .arg(obj["name"].toString(), part)});
                    }
                    const auto model = params["material_model"].toString();
                    if (!spec("material_parameters", {}).contains(model))
                    {
                        invalid(owner, "material_model · " + model);
                    }
                    if (model == "Ogden")
                    {
                        const auto count = [](const QJsonValue &value) -> qsizetype
                        {
                            if (value.isDouble())
                            {
                                return 1;
                            }
                            const auto terms = value.toArray();
                            return std::all_of(terms.begin(), terms.end(), [](QJsonValue v) { return v.isDouble(); })
                                       ? terms.size()
                                       : 0;
                        };
                        if (!count(params["mu"]) || count(params["mu"]) != count(params["alpha"]))
                        {
                            errors.append({owner, t("Ogden requires one modulus μ for each exponent α.",
                                                    "Ogden 模型的剪切模量 μ 和指数 α 必须非空且一一对应。")});
                        }
                    }
                }
                for (const QJsonValue field : spec(kind, typeName(obj))["fields"].toArray())
                {
                    const auto key = field["key"].toString();
                    const auto value = params[key];
                    const int size =
                        field["type"].toString().startsWith("vec") ? field["type"].toString().mid(3).toInt() : 0;
                    if (size && !(key == "bounding_box" && params.contains("file")))
                    {
                        const auto array = value.toArray();
                        if (array.size() != size ||
                            !std::all_of(array.begin(), array.end(), [](QJsonValue v) { return v.isDouble(); }))
                        {
                            invalid(owner, label(field["label"]));
                        }
                    }
                    if (kind == "surface" && (key == "r0" || key == "length") && value.toDouble() <= 0)
                    {
                        invalid(owner, label(field["label"]) + " > 0");
                    }
                }
            }
            if (obj["type"] == "SIMP_BSPFieldMaterials")
            {
                if (obj["elementname"].toString().trimmed().isEmpty())
                {
                    errors.append(
                        {owner, t("Select an element block for SIMP material %1", "请为 SIMP 材料 %1 选择单元集")
                                    .arg(get(m_document, owner)["name"].toString())});
                }
            }
            if (obj["type"] == "SIMP_BSPFieldMaterials" && !obj.contains("file"))
            {
                const auto box = obj["bounding_box"].toArray();
                const auto spacing = obj["simp_field_resolution"].toDouble();
                const auto degree = obj["degree"].toInt();
                bool valid = box.size() == 6 && spacing > 0 && degree > 0;
                for (int axis = 0; valid && axis < 3; ++axis)
                {
                    const auto extent = box.at(2 * axis + 1).toDouble() - box.at(2 * axis).toDouble();
                    valid = extent / spacing >= degree;
                }
                if (!valid)
                {
                    errors.append({owner, t("Check the SIMP bounds and field spacing. Each span must cover at least "
                                            "the spline degree times the spacing. Use Fit to part to reset the bounds.",
                                            "请检查 SIMP 设计域范围和密度场分辨率。各方向跨度至少应为 B 样条次数与"
                                            "分辨率的乘积。可点击“按部件范围填充”重设范围。")});
                }
            }
            if (obj["type"] == "python" && obj["steps"].toArray().isEmpty())
            {
                errors.append({section(m_document, "objective"),
                               t("A Python variable needs load cases", "Python 变量需要指定工况")});
            }
            for (const auto &key : obj.keys())
            {
                const auto field = obj.value(key);
                if ((key == "path_stl" || key == "mesh_file" || key == "file") &&
                    !QFileInfo(QDir(m_base), field.toString()).isFile())
                {
                    errors.append({owner, t("Missing asset · ", "缺少资产 · ") + field.toString()});
                }
                else if (key == "file" && (obj["type"] == "SIMP_BSPFieldMaterials" || obj["type"] == "bsp_file" ||
                                           obj["type"] == "cpgeo_file"))
                {
                    const auto &initial = initialDesign(obj, m_base);
                    if (!initial.error.isEmpty())
                    {
                        errors.append({owner, t("Invalid initial design · ", "初始解读取失败 · ") + initial.error});
                    }
                }
                if (field.isString())
                {
                    QString family;
                    if (key == "part_name")
                    {
                        family = "part";
                    }
                    if (key == "material_name")
                    {
                        family = "material";
                    }
                    if (key.startsWith("rp_name"))
                    {
                        family = "ReferencePoint";
                    }
                    if (!family.isEmpty() && !names(m_document, family).contains(field.toString()))
                    {
                        errors.append(
                            {owner, t("Unknown reference · ", "引用无效 · ") + key + " = " + field.toString()});
                    }
                }
                else
                {
                    self(self, field, child(path, key), owner);
                }
            }
        };
        visit(visit, m_document, {}, "/root");
        return errors;
    }
}
