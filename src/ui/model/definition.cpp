#include "definition.h"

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

    PartSets partSets(const QJsonObject &part, const QString &base, int faceCount)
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
        PartSets sets{part["name"].toString(), {"all"}, {exterior}, {"C3D4"}};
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
        sets.nodes << "surface_all";
        if (type == "CADPart")
        {
            for (int i = 0; i < faceCount; ++i)
            {
                const auto name = "face_" + QString::number(i);
                sets.surfaces << name;
                sets.nodes << name + "_nodes";
            }
        }
        else
        {
            sets.surfaces.prepend("extern");
            QStringList ends;
            int count = 0;
            for (const QJsonValue node : part["children"].toArray())
            {
                if (node["kind"] != "surface")
                {
                    continue;
                }
                const auto prefix = "surface_" + QString::number(count++) + "_";
                sets.surfaces << prefix + "All";
                sets.nodes << prefix + "All";
                const auto surface = typeName(node.toObject());
                if (surface == "bsp_cylinder" ||
                    (surface == "cpgeo_cylinder" && node["params"]["fix_end_caps"].toBool(true)))
                {
                    ends << prefix + "Bottom" << prefix + "Head";
                }
            }
            if (type == "OffsetBoundaryPart")
            {
                sets.elements << "C3D6";
                for (int i = 1; i < count; ++i)
                {
                    const auto name = "surface_" + QString::number(i) + "_offset";
                    sets.nodes << name;
                    sets.surfaces << name;
                }
            }
            sets.nodes << ends;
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

    QJsonObject defaults(const QString &family, const QString &type, const QString &model)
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

    // Only change reference fields, never script contents, file paths or unrelated names.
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
              "parameters", "jacobian_needed"}}};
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
            if (family == "variable" && key == "objective_function")
            {
                auto expression = obj["expression"].toString();
                obj["expression"] =
                    expression.replace(QRegularExpression("\\b" + QRegularExpression::escape(before) + "\\b"), after);
            }
            for (const auto &field : obj.keys())
            {
                obj[field] = self(self, obj.value(field), field, key);
            }
            return obj;
        };
        return rewrite(rewrite, document, {}, {}).toObject();
    }

    QJsonObject generateCases(QJsonObject document, const QString &termPath)
    {
        auto term = get(document, termPath).toObject();
        auto inputs = term["inputs"].toArray();
        const auto dimension = term["kind"] == QStringLiteral("workspace_plane") ? 2 : 3;
        const int order = term["gauss_order"].toInt();
        if (inputs.size() != dimension || order < 1 || order > 64)
        {
            throw std::runtime_error("Check workspace dimension and Gauss order (1–64)");
        }
        const auto channels = amplitudes(document);
        QJsonObject base;
        for (const auto &key : channels.keys())
        {
            QJsonArray zero;
            for (qsizetype i = 0; i < channels[key].toArray().size(); ++i)
            {
                zero.append(0.);
            }
            base[key] = zero;
        }
        QJsonArray seen;
        for (const QJsonValue input : inputs)
        {
            if (input["upper"].toDouble() <= 0. || input["parameters"].toArray().empty())
            {
                throw std::runtime_error("Each workspace input needs a positive bound and at least one load");
            }
            for (const QJsonValue p : input["parameters"].toArray())
            {
                const int index = p[1].toInt(-1);
                if (index < 0 || index >= base[p[0].toString()].toArray().size() || seen.contains(p))
                {
                    throw std::runtime_error("Unknown or duplicate workspace load parameter");
                }
                seen.append(p);
            }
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
        for (const auto &id : owned.keys())
        {
            if (owned[id] == owner)
            {
                cases.remove(id);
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
