#include "definition.h"
#include "initial_design.h"

#include <QDir>
#include <QFile>
#include <QLocale>
#include <QLibrary>
#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>

#include <cmath>
#include <numbers>
#include <stdexcept>

namespace morphopt::ui::definition
{
    QList<PartSets> inpParts(const QString &path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        {
            return {};
        }
        QList<PartSets> parts;
        bool active = false;
        while (!file.atEnd())
        {
            const auto row = file.readLine().trimmed();
            if (!row.startsWith('*') || row.startsWith("**"))
            {
                continue;
            }
            const auto fields = QString::fromUtf8(row).split(',');
            const auto key = fields.first().trimmed().toLower();
            auto attribute = [&](const QString &name)
            {
                for (const auto &field : fields)
                {
                    if (field.section('=', 0, 0).trimmed().toLower() == name)
                    {
                        return field.section('=', 1).trimmed().remove('"');
                    }
                }
                return QString{};
            };
            if (key == "*part")
            {
                parts.append(PartSets{attribute("name"), {}, {}, {}});
                active = true;
            }
            else if (key == "*end part")
            {
                active = false;
            }
            else if (active && key == "*element")
            {
                auto name = attribute("elset");
                if (name.isEmpty())
                {
                    name = attribute("type");
                }
                if (!name.isEmpty() && !parts.last().elements.contains(name))
                {
                    parts.last().elements.append(name);
                }
            }
            else if (active && (key == "*nset" || key == "*node" || key == "*surface"))
            {
                const bool surface = key == "*surface";
                auto &list = surface ? parts.last().surfaces : parts.last().nodes;
                const auto name = attribute(surface ? "name" : "nset");
                if (!name.isEmpty() && !list.contains(name))
                {
                    list.append(name);
                }
            }
        }
        return parts;
    }

    bool hasEndCaps(const QJsonObject &params, const QString &base)
    {
        if (params["type"] == "cpgeo_file" || params["type"] == "bsp_file")
        {
            return initialDesign(params, base).hasCaps;
        }
        return params["type"] == "bsp_cylinder" ||
               (params["type"] == "cpgeo_cylinder" && params["fix_end_caps"].toBool(true));
    }

    QList<BoundarySurface> boundarySurfaces(const QJsonObject &part, const QJsonArray &updates)
    {
        QHash<int, QJsonObject> relations;
        for (const QJsonValue update : updates)
        {
            if (update["part_name"] != part["name"])
            {
                continue;
            }
            for (const QJsonValue rule : update["symmetry_constraints"].toArray())
            {
                if (rule["type"].toString().endsWith("Relation"))
                {
                    relations.insert(rule["related_surface_index"].toInt(), rule.toObject());
                }
            }
        }
        QList<QJsonObject> surfaces;
        for (const QJsonValue node : part["children"].toArray())
        {
            if (node["kind"] == "surface")
            {
                surfaces.append(node["params"].toObject());
            }
        }
        QList<BoundarySurface> resolved;
        for (int i = 0; i < surfaces.size(); ++i)
        {
            int source = i;
            QList<QJsonArray> poses;
            while (relations.contains(source) && poses.size() < relations.size())
            {
                const auto rule = relations.value(source);
                poses.prepend(rule["params"]["pose"].toArray());
                source = rule["surface_index"].toInt();
            }
            resolved.append(
                BoundarySurface{relations.contains(source) ? QJsonObject{} : surfaces.value(source), poses});
        }
        return resolved;
    }

    QString instanceField(const QString &setField)
    {
        if (setField.startsWith("surface_name"))
        {
            return "instance_name" + setField.sliced(QStringLiteral("surface_name").size());
        }
        return setField == "set_nodes_name" || setField == "element_name" ? QStringLiteral("instance_name") : QString{};
    }

    QStringList PartSets::forField(const QString &key) const
    {
        return key == "set_nodes_name" ? nodes : key.startsWith("element") ? elements : surfaces;
    }

    PartSets partSets(const QJsonObject &part, const QString &base, int faceCount, const QJsonArray &updates)
    {
        const auto params = part["params"].toObject();
        const auto type = typeName(part);
        if (type == "INPPart")
        {
            const auto catalog = inpParts(QDir(base).absoluteFilePath(params["mesh_file"].toString()));
            const auto name = params["inp_part_name"].toString();
            for (const auto &entry : catalog)
            {
                if (entry.name == name || (name.isEmpty() && catalog.size() == 1))
                {
                    return entry;
                }
            }
            return {};
        }
        auto exterior = params["exterior_surface"].toString();
        if (exterior.isEmpty())
        {
            exterior = "extern";
        }
        PartSets sets{part["name"].toString(), {}, {}, {"C3D4"}};
        if (type == "BoxPart" || type == "CADPart")
        {
            sets.nodes << "all";
            sets.surfaces << exterior << "part_extern";
        }
        if (type == "BoxPart")
        {
            sets.elements = {"C3D8"};
            for (const QString &axis : {"xmin", "xmax", "ymin", "ymax", "zmin", "zmax"})
            {
                sets.nodes << "nodes_" + axis;
                sets.surfaces << "surface_" + axis;
            }
            return sets;
        }
        if (type == "CADPart")
        {
            sets.nodes << "surface_all";
            for (int i = 0; i < faceCount; ++i)
            {
                const auto name = "face_" + QString::number(i);
                sets.surfaces << name;
                sets.nodes << name + "_nodes";
            }
        }
        else
        {
            // BoundaryPart registers only its surface sets. The display field references
            // one of them and does not create a new set.
            const bool offset = type == "OffsetBoundaryPart";
            if (offset)
            {
                sets.elements << "C3D6";
            }
            const auto surfaces = boundarySurfaces(part, updates);
            for (int i = 0; i < surfaces.size(); ++i)
            {
                const auto prefix = "surface_" + QString::number(i) + "_";
                const auto &surface = surfaces.at(i).params;
                sets.surfaces << prefix + "All";
                sets.nodes << prefix + "All";
                if (hasEndCaps(surface, base))
                {
                    sets.nodes << prefix + "Bottom" << prefix + "Head";
                }
                if (offset && i > 0)
                {
                    sets.nodes << prefix + "offset";
                    sets.surfaces << prefix + "offset";
                }
            }
        }
        sets.surfaces.removeDuplicates();
        return sets;
    }

    QStringList liveOperations(const QJsonArray &children, int limit)
    {
        QStringList ids;
        for (int i = 0; i < limit && i < children.size(); ++i)
        {
            const auto operation = children.at(i);
            if (operation["kind"] != "cad_operation")
            {
                continue;
            }
            const auto params = operation["params"];
            for (const auto &key : {"object_id", "tool_id", "input_id"})
            {
                ids.removeAll(params[key].toString());
            }
            ids.append(params["operation_id"].toString());
        }
        return ids;
    }

    QStringList devices()
    {
        // Avoid a LibTorch dependency in the desktop executable. CUDA honors
        // CUDA_VISIBLE_DEVICES when cuInit creates its logical device list.
        static const auto available = []
        {
            QStringList result{"cpu"};
            if (qEnvironmentVariableIsSet("CUDA_VISIBLE_DEVICES") &&
                qEnvironmentVariableIsEmpty("CUDA_VISIBLE_DEVICES"))
            {
                return result;
            }
#if defined(Q_OS_WIN)
            QLibrary driver("nvcuda");
#elif defined(Q_OS_LINUX)
            QLibrary driver("cuda", 1);
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
            const auto init = reinterpret_cast<int (*)(unsigned int)>(driver.resolve("cuInit"));
            const auto count = reinterpret_cast<int (*)(int *)>(driver.resolve("cuDeviceGetCount"));
            int n = 0;
            if (init && count && init(0) == 0 && count(&n) == 0)
                for (int index = 0; index < n; ++index)
                    result << "cuda:" + QString::number(index);
#endif
            return result;
        }();
        return available;
    }

    QString numberText(double value)
    {
        auto text = QString::number(value, std::abs(value) >= 1.e-4 && std::abs(value) < 1.e16 ? 'f' : 'g',
                                    QLocale::FloatingPointShortest);
        if (!text.contains('.') && !text.contains('e'))
        {
            text += ".0";
        }
        return text;
    }

    QStringList objectiveNames(const QJsonValue &params)
    {
        QStringList names;
        const auto terms = params["objective_terms"].toArray();
        for (int i = 0; i < terms.size(); ++i)
        {
            names << "term_" + QString::number(i);
        }
        return names + params["objective_function"]["variables"].toObject().keys();
    }

    // Skip function names and exponents such as the e in 1.e-3. The kernel parses the saved expression.
    static const QString objectiveVariablePattern = R"((?<![\w.])%1\b(?!\s*\())";

    QStringList objectiveMetrics(const QString &expression, const QStringList &names)
    {
        if (expression.contains('?') || expression.count('(') != expression.count(')'))
        {
            return {};
        }
        QStringList entries;
        static const QRegularExpression variable(objectiveVariablePattern.arg("[A-Za-z_]\\w*"));
        auto matches = variable.globalMatch(expression);
        while (matches.hasNext())
        {
            entries << matches.next().captured();
        }
        const QSet<QString> declared(names.begin(), names.end());
        if (declared.size() != names.size() || QSet<QString>(entries.begin(), entries.end()) != declared)
        {
            return {};
        }
        return entries;
    }

    void replaceObjectiveReference(QString &expression, const QString &before, const QString &after)
    {
        expression.replace(QRegularExpression(objectiveVariablePattern.arg(QRegularExpression::escape(before))), after);
    }

    QString child(const QString &path, QString key)
    {
        return path + "/" + key.replace("~", "~0").replace("/", "~1");
    }

    static QStringList split(const QString &path)
    {
        QStringList keys = path.split('/');
        keys.removeFirst();
        for (QString &key : keys)
        {
            key.replace("~1", "/").replace("~0", "~");
        }
        return keys;
    }

    QJsonValue get(QJsonValue value, const QString &path)
    {
        for (const auto &key : split(path))
        {
            value = value.isArray() ? value.toArray().at(key.toInt()) : value.toObject().value(key);
        }
        return value;
    }

    QJsonObject put(QJsonObject document, const QString &path, const QJsonValue &value)
    {
        const auto keys = split(path);
        const auto write = [&](const auto &self, const QJsonValue &parent, qsizetype depth) -> QJsonValue
        {
            if (depth == keys.size())
            {
                return value;
            }
            const auto &key = keys.at(depth);
            if (parent.isArray())
            {
                auto array = parent.toArray();
                const int row = key.toInt();
                if (row < 0 || row >= array.size())
                {
                    return array;
                }
                const auto updated = self(self, array.at(row), depth + 1);
                if (updated.isUndefined())
                {
                    array.removeAt(row);
                }
                else
                {
                    array.replace(row, updated);
                }
                return array;
            }
            auto obj = parent.toObject();
            obj.insert(key, self(self, obj.value(key), depth + 1));
            return obj;
        };
        return write(write, document, 0).toObject();
    }

    QString section(const QJsonObject &document, const QString &kind)
    {
        const auto sections = get(document, "/root/children").toArray();
        for (qsizetype i = 0; i < sections.size(); ++i)
        {
            if (sections.at(i)["kind"] == kind)
            {
                return "/root/children/" + QString::number(i);
            }
        }
        return {};
    }

    QJsonObject spec(const QString &family, const QString &type)
    {
        static const auto catalog = []
        {
            QFile file(":/model/definitions.json");
            if (!file.open(QIODevice::ReadOnly))
            {
                throw std::runtime_error("Missing task field definitions");
            }
            return QJsonDocument::fromJson(file.readAll()).object();
        }();
        const auto group = catalog[family].toObject();
        return type.isEmpty() ? group : group[type].toObject();
    }

    QJsonObject defaults(const QString &family, const QString &type, const QString &model, bool fromFile)
    {
        const auto fields = spec(family, type)["fields"].toArray();
        const auto models = spec("material_parameters", {});
        auto selected = models[model.isEmpty() ? "NeoHookeanLnJ" : model].toArray();
        if (type == "SIMP_BSPFieldMaterials" && (model.isEmpty() || model.startsWith("NeoHookean")))
        {
            selected = {"mumax", "kappamax"};
        }
        QJsonObject values;
        for (const QJsonValue field : fields)
        {
            const QString key = field["key"].toString();
            if (type == "SIMP_BSPFieldMaterials" &&
                (fromFile ? key == "bounding_box" || key == "simp_field_resolution" || key == "degree" ||
                                key == "initial_ratio"
                          : key == "file"))
            {
                continue;
            }
            if (family == "material" && !selected.contains(key))
            {
                bool coefficient = key == "mumax" || key == "kappamax";
                for (const auto group : models)
                {
                    coefficient |= group.toArray().contains(key);
                }
                if (coefficient)
                {
                    continue;
                }
            }
            values[key] = key == "material_model" && !model.isEmpty() ? QJsonValue(model) : field["default"];
        }
        return values;
    }

    QString typeName(const QJsonObject &node)
    {
        return node["params"]["type"].toString(node["params"]["operation_type"].toString(node["kind"].toString()));
    }

    QStringList surfaceTypes(const QJsonObject &part)
    {
        QStringList types;
        for (const QJsonValue entry : part["children"].toArray())
        {
            if (entry["kind"] == "surface")
            {
                types.append(typeName(entry.toObject()));
            }
        }
        return types;
    }

    // Surface indices are local to the target part. Preserve existing entries, including symbolic constants.
    QJsonValue distanceMatrix(const QJsonValue &value, int count)
    {
        if (!value.isArray())
        {
            return value;
        }
        const auto rows = value.toArray();
        QJsonArray result;
        for (int i = 0; i < count; ++i)
        {
            const auto row = rows.at(i);
            const auto source = row.isDouble() ? QJsonArray{row} : row.toArray();
            QJsonArray next;
            for (int j = 0; j < count; ++j)
            {
                next.append(j < source.size() ? source.at(j) : QJsonValue(2.5));
            }
            result.append(next);
        }
        return result;
    }

    QJsonObject updaterItem(const QString &family, const QString &type, int count)
    {
        QJsonObject result{{"type", type}, {"params", defaults(family, type)}};
        if (type == "Distance")
        {
            result["params"] = QJsonObject{{"min_distance", distanceMatrix(QJsonArray{}, count)}};
        }
        if (family == "surface_constraint")
        {
            result["surface_index"] = QJsonValue::Null;
            if (type.endsWith("Relation"))
            {
                result["related_surface_index"] = QJsonValue::Null;
            }
        }
        return result;
    }

    QStringList missingOffsetPenalties(const QJsonArray &terms)
    {
        auto missing = offsetPenalties;
        for (const QJsonValue term : terms)
        {
            missing.removeOne(term["type"].toString());
        }
        return missing;
    }

    QJsonArray retargetPenalties(QJsonArray terms, const QJsonObject &from, const QJsonObject &to)
    {
        const auto count = surfaceTypes(to).size();
        const bool offset = typeName(to) == "OffsetBoundaryPart";
        for (int i = terms.size() - 1; i >= 0; --i)
        {
            const auto type = terms.at(i)["type"].toString();
            if (type == "Distance")
            {
                const auto matrix = terms.at(i)["params"]["min_distance"];
                terms[i] = put(terms.at(i).toObject(), "/params/min_distance", distanceMatrix(matrix, count));
            }
            else if (!offset && offsetPenalties.contains(type))
            {
                terms.removeAt(i);
            }
        }
        if (offset && typeName(from) != "OffsetBoundaryPart")
        {
            for (const auto &type : missingOffsetPenalties(terms))
            {
                terms.append(updaterItem("penalty_term", type));
            }
        }
        return terms;
    }

    QJsonObject updaterDefaults(bool material, const QJsonObject &part)
    {
        const auto count = surfaceTypes(part).size();
        auto types =
            material ? QStringList{"MinValue", "MaxValue", "VolFrac"} : QStringList{"Fairness", "Distance", "Cylinder"};
        if (!material && typeName(part) == "OffsetBoundaryPart")
        {
            types += offsetPenalties;
        }
        QJsonArray penalties;
        for (const auto &type : types)
        {
            penalties.append(updaterItem("penalty_term", type, count));
        }
        return {
            {material ? "material_name" : "part_name", ""},
            {"max_step_iter", 50},
            {"max_step_length", material ? 1. : .5},
            {"update_strategy", updaterItem("strategy", material ? "FixedUpdate" : "AdaptiveShapeUpdate")},
            {"objective_functions",
             QJsonArray{updaterItem("objective_term", material ? "Sensitivity" : "ShapeDerivative")}},
            {"constraints", penalties},
            {material ? "if_update" : "symmetry_constraints", material ? QJsonValue(true) : QJsonValue(QJsonArray{})}};
    }

    QJsonObject node(const QString &kind, const QString &name, const QString &type)
    {
        auto params = defaults(kind, type.isEmpty() ? kind : type);
        if (kind == "cad_operation")
        {
            params["operation_type"] = type;
            params["operation_id"] = name;
        }
        else if (!type.isEmpty())
        {
            params["type"] = type;
        }
        else if (kind == "steps")
        {
            params["step_values"] = QJsonObject{};
        }
        else if (kind == "updater")
        {
            params = {{"geometry", QJsonArray{}}, {"materials", QJsonArray{}}};
        }
        else if (kind == "objective")
        {
            params["objective_function"] = QJsonObject{{"expression", ""}, {"variables", QJsonObject{}}};
        }
        else if (kind == "solver")
        {
            params["task_step_list"] = QJsonArray{};
        }
        QJsonArray children;
        if (kind == "part")
        {
            children.append(node("instance", name + "-1"));
        }
        return {{"kind", kind}, {"name", name}, {"params", params}, {"children", children}};
    }

    QStringList names(const QJsonObject &document, const QString &family)
    {
        if (family == "case")
        {
            return get(document, section(document, "steps") + "/params/step_values").toObject().keys();
        }
        QStringList result;
        const auto collect = [&](const auto &self, const QJsonValue &node) -> void
        {
            if (node["kind"] == family || typeName(node.toObject()) == family)
            {
                const auto id = node["params"]["operation_id"].toString(node["name"].toString());
                if (!id.isEmpty())
                {
                    result << id;
                }
            }
            for (const auto sub : node["children"].toArray())
            {
                self(self, sub);
            }
        };
        collect(collect, document["root"]);
        return result;
    }

    QJsonArray loadDefaults(const QString &type, QJsonArray values)
    {
        const auto fields = spec("fea_component", type)["values"].toArray();
        for (auto i = values.size(); i < fields.size(); ++i)
        {
            values.append(fields.at(i)["default"]);
        }
        return values;
    }

    QJsonObject amplitudes(const QJsonObject &document)
    {
        QJsonObject result;
        for (const QJsonValue component : get(document, section(document, "loads") + "/children").toArray())
        {
            const auto fields = spec("fea_component", typeName(component.toObject()))["amplitudes"].toArray();
            if (!fields.empty())
            {
                result[component["name"].toString()] = fields;
            }
        }
        return result;
    }

    // Rewrite declared references and exact load-case literals in inline callbacks only.
    QJsonObject rename(const QJsonObject &document, const QString &family, const QString &before, const QString &after)
    {
        if (before.isEmpty() || before == after)
        {
            return document;
        }
        static const QHash<QString, QStringList> refs{
            {"part", {"part_name"}},
            {"instance", {"instance_name", "instance_name1", "instance_name2", "obj_name"}},
            {"material", {"material_name"}},
            {"cad_operation", {"input_id", "object_id", "tool_id"}},
            {"case", {"step", "step_name", "steps", "case_names", "task_step_list"}},
            {"fea_component",
             {"rp_name", "rp_name1", "rp_name2", "reference_point", "reference_point_name", "obj_name", "loads",
              "parameters"}}};
        const auto keys = refs.value(family);
        const auto rewrite = [&](const auto &self, QJsonValue value, const QString &key,
                                 const QString &group) -> QJsonValue
        {
            if (value.isString() && keys.contains(key) && value == before)
            {
                return after;
            }
            if (value.isArray())
            {
                QJsonArray array;
                for (const auto item : value.toArray())
                {
                    array.append(self(self, item, key, group));
                }
                return array;
            }
            if (!value.isObject())
            {
                return value;
            }
            auto obj = value.toObject();
            const bool renameKey = (family == "case" && (key == "step_values" || key == "generated_by")) ||
                                   (family == "fea_component" && group == "step_values") ||
                                   (family == "variable" && key == "variables");
            if (renameKey && obj.contains(before))
            {
                obj.insert(after, obj.take(before));
            }
            if (family == "case" && group == "variables" && value["type"] == "python" && value["source"].isString())
            {
                auto source = value["source"].toString();
                const auto parsed = inspectCallback(source, value["function"].toString());
                // JSON double-quoted strings are valid Python literals. Replace from the end
                // so Unicode, comments and all text outside the matched tokens stay intact.
                const auto quoted = QString::fromUtf8(QJsonDocument(QJsonArray{after}).toJson(QJsonDocument::Compact))
                                        .mid(1)
                                        .chopped(1);
                for (auto it = parsed.literals.crbegin(); it != parsed.literals.crend(); ++it)
                {
                    if (it->value == before)
                    {
                        source.replace(it->start, it->end - it->start, quoted);
                    }
                }
                obj["source"] = source;
            }
            if (family == "variable" && key == "objective_function" && obj.contains("expression"))
            {
                auto expression = obj["expression"].toString();
                replaceObjectiveReference(expression, before, after);
                obj["expression"] = expression;
            }
            for (const auto &field : obj.keys())
            {
                // Read the original instance even if its field has already been cleared.
                if (family == "instance" && after.isEmpty() && key == "params" && value[instanceField(field)] == before)
                {
                    obj[field] = "";
                    continue;
                }
                obj[field] = self(self, obj.value(field), field, key);
            }
            return obj;
        };
        return rewrite(rewrite, document, {}, {}).toObject();
    }

    static QString workspaceInputIssue(const QJsonValue &term, const QJsonObject &channels, bool chinese)
    {
        const auto t = [chinese](const char *en, const char *zh) { return QString::fromUtf8(chinese ? zh : en); };
        const auto kind = term["kind"].toString("workspace_plane");
        if (kind != "workspace_plane" && kind != "workspace_space" && kind != "workspace_pose" &&
            kind != "workspace_rotation")
        {
            return t("Select a valid workspace type.", "请选择有效的工作空间类型。");
        }
        if (!term["gauss_order"].isUndefined() && term["gauss_order"].toInt() < 1)
        {
            return t("Gauss order must be a positive integer.", "高斯阶数必须为正整数。");
        }
        const auto inputs = term["inputs"].toArray();
        const int dimension = kind == "workspace_plane" ? 2 : 3;
        if (inputs.size() != dimension)
        {
            return t("%1 independent inputs selected. This workspace requires %2. Select the corresponding load "
                     "parameters.",
                     "当前已选择 %1 个独立输入，该工作空间需要 %2 个。请勾选对应的载荷参数。")
                .arg(inputs.size())
                .arg(dimension);
        }
        QJsonArray seen;
        for (const QJsonValue input : inputs)
        {
            const auto upper = input["upper"].toDouble();
            if (upper <= 0. || !std::isfinite(upper))
            {
                return t("Load limits must be positive finite numbers.", "载荷上限须为有限正数。");
            }
            const auto parameters = input["parameters"].toArray();
            if (parameters.isEmpty())
            {
                return t("Each workspace input needs at least one load parameter.",
                         "每个工作空间输入至少包含一个载荷参数。");
            }
            for (const QJsonValue parameter : parameters)
            {
                const int index = parameter[1].toInt(-1);
                if (parameter.toArray().size() != 2 || !parameter[0].isString() || index < 0 ||
                    index >= channels[parameter[0].toString()].toArray().size() || seen.contains(parameter))
                {
                    return t("Load parameters must exist and belong to only one independent input.",
                             "载荷参数须存在，且只能属于一个独立输入。");
                }
                seen.append(parameter);
            }
        }
        return {};
    }

    QString workspaceIssue(const QJsonObject &document, const QJsonValue &term, bool chinese)
    {
        const auto t = [chinese](const char *en, const char *zh) { return QString::fromUtf8(chinese ? zh : en); };
        if (!names(document, "ReferencePoint").contains(term["reference_point_name"].toString()))
        {
            return t("Select the reference point for this workspace.", "请选择工作空间对应的参考点。");
        }
        const auto error = workspaceInputIssue(term, amplitudes(document), chinese);
        if (!error.isEmpty())
        {
            return error;
        }
        if (!term["normalization"].isUndefined() && term["normalization"].toDouble() <= 0.)
        {
            return t("Workspace normalization must be positive.", "工作空间归一化尺度须为正数。");
        }
        const auto ids = term["case_names"].toArray();
        if (ids.isEmpty())
        {
            return t("No workspace cases are linked. Change inputs, limits or Gauss order to generate cases.",
                     "当前未关联工作空间工况。修改载荷输入、上限或高斯阶数可生成工况。");
        }
        const qint64 order = term["gauss_order"].toInt(2);
        const bool plane = term["kind"].toString("workspace_plane") == "workspace_plane";
        if (plane ? ids.size() != 4 * order : ids.size() % 6 != 0 || ids.size() / 6 != order * order)
        {
            return t("Workspace case count does not match Gauss order %1. Change the order to regenerate cases.",
                     "工作空间工况数与高斯阶数 %1 不符。请调整阶数以重新生成工况。")
                .arg(order);
        }
        const auto cases = get(document, section(document, "steps") + "/params/step_values").toObject();
        for (const QJsonValue id : ids)
        {
            if (!id.isString() || !cases.contains(id.toString()))
            {
                return t("Missing workspace case · %1", "缺少工作空间工况 · %1").arg(id.toString());
            }
        }
        return {};
    }

    QJsonObject generateCases(QJsonObject document, const QString &termPath)
    {
        auto term = get(document, termPath).toObject();
        const auto inputs = term.value("inputs").toArray();
        const auto dimension = term.value("kind").toString("workspace_plane") == "workspace_plane" ? 2 : 3;
        const int order = term.value("gauss_order").toInt(2);
        if (order > 64)
        {
            throw std::runtime_error("The editor generates workspaces up to Gauss order 64");
        }
        QJsonObject base;
        for (const QJsonValue load : get(document, section(document, "loads") + "/children").toArray())
        {
            const auto values = loadDefaults(typeName(load.toObject()));
            if (!values.isEmpty())
            {
                base[load["name"].toString()] = values;
            }
        }
        const auto error = workspaceInputIssue(term, base, false);
        if (!error.isEmpty())
        {
            throw std::runtime_error(error.toStdString());
        }

        // Legendre roots on [0,1]. Only abscissas are needed to prepare load cases.
        QList<double> roots;
        for (int i = 0; i < order; ++i)
        {
            double x = -std::cos(std::numbers::pi * (i + .75) / (order + .5));
            for (int iter = 0; iter < 30; ++iter)
            {
                double p = 1., prev = 0.;
                for (int k = 1; k <= order; ++k)
                {
                    double next = ((2 * k - 1) * x * p - (k - 1) * prev) / k;
                    prev = p;
                    p = next;
                }
                const double delta = p * (x * x - 1.) / (order * (x * p - prev));
                x -= delta;
                if (std::abs(delta) < 1e-15)
                {
                    break;
                }
            }
            roots << .5 * (1. + x);
        }
        const auto stepsPath = section(document, "steps") + "/params";
        auto steps = get(document, stepsPath).toObject();
        auto owned = steps["generated_by"].toObject();
        auto cases = steps["step_values"].toObject();
        const auto owner = term["id"].toString(QUuid::createUuid().toString(QUuid::Id128));
        const auto retained = caseReferences(document, termPath).retained;
        for (const auto &id : owned.keys())
        {
            if (owned[id] == owner)
            {
                // A shared sample becomes an independent case. Keep its original amplitudes
                // and let the new sample use a fresh name if the indices overlap.
                if (!retained.contains(id))
                {
                    cases.remove(id);
                }
                owned.remove(id);
            }
        }
        QJsonArray names;
        const auto prefix =
            term["name"].toString("workspace_" + QString::number(termPath.section('/', -1).toInt() + 1));
        for (int axis = 0; axis < dimension; ++axis)
        {
            for (int side = 0; side < 2; ++side)
            {
                for (double x : roots)
                {
                    for (double y : (dimension == 2 ? QList<double>{0.} : roots))
                    {
                        double coords[3] = {};
                        coords[axis] = side;
                        coords[(axis + 1) % dimension] = x;
                        if (dimension == 3)
                        {
                            coords[(axis + 2) % 3] = y;
                        }
                        QJsonObject loads = base;
                        for (int i = 0; i < dimension; ++i)
                        {
                            const auto entry = inputs.at(i);
                            for (const auto p : entry["parameters"].toArray())
                            {
                                auto data = loads[p[0].toString()].toArray();
                                data.replace(p[1].toInt(), coords[i] * entry["upper"].toDouble());
                                loads[p[0].toString()] = data;
                            }
                        }
                        const auto baseName = prefix + "_case_" + QString::number(names.size() + 1);
                        QString name = baseName;
                        for (int i = 2; cases.contains(name); ++i)
                        {
                            name = baseName + "_" + QString::number(i);
                        }
                        cases[name] = loads;
                        owned[name] = owner;
                        names.append(name);
                    }
                }
            }
        }
        term["id"] = owner;
        term["case_names"] = names;
        term.remove("case_signature");
        steps["step_values"] = cases;
        steps["generated_by"] = owned;
        return put(put(document, stepsPath, steps), termPath, term);
    }
}
