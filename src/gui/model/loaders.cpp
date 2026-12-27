#include "loaders.h"
#include "definition.h"

#include <QHash>

namespace morphopt::gui::definition
{
    namespace
    {
        const QStringList sections{"geometry", "loads", "steps", "materials", "objective", "solver", "updater"};

        struct Reader
        {
            bool chinese;
            QStringList issues;
            QHash<QString, QJsonObject> parts;
            int total = 0;

            void missing(const QString &path, const QString &fields)
            {
                issues << QString(chinese ? "%1：缺失内容已采用默认值：%2。"
                                          : "%1: used defaults for missing entries: %2.")
                              .arg(path, fields);
            }

            void skip(const QString &path, const QString &reason = {})
            {
                issues << QString(chinese ? "%1：已跳过无法读取或不支持的内容（%2）。"
                                          : "%1: skipped unsupported or unreadable content (%2).")
                              .arg(path, reason.isEmpty() ? (chinese ? "应为对象" : "expected an object") : reason);
            }

            QJsonObject mapping(const QJsonValue &value, QJsonObject result, const QString &path,
                                const QStringList &optional = {})
            {
                if (!value.isObject())
                {
                    skip(path);
                    return result;
                }
                const auto source = value.toObject();
                auto absent = result.keys();
                QStringList unknown;
                for (auto it = source.begin(); it != source.end(); ++it)
                {
                    if (absent.removeOne(it.key()) || optional.contains(it.key()))
                    {
                        result[it.key()] = it.value();
                    }
                    else
                    {
                        unknown << it.key();
                    }
                }
                if (!unknown.isEmpty())
                {
                    issues << QString(chinese ? "%1：已忽略不支持的字段：%2。" : "%1: ignored unsupported fields: %2.")
                                  .arg(path, unknown.join(", "));
                }
                if (!absent.isEmpty() && !path.endsWith(".params"))
                {
                    missing(path, absent.join(", "));
                }
                return result;
            }

            QJsonArray sequence(const QJsonValue &value, const QString &path, const auto &project)
            {
                if (!value.isArray())
                {
                    skip(path, chinese ? "应为列表" : "expected a list");
                }
                const auto source = value.toArray();
                QJsonArray result;
                for (int i = 0; i < source.size(); ++i)
                {
                    const auto where = path + "[" + QString::number(i) + "]";
                    if (!source.at(i).isObject())
                    {
                        skip(where);
                        continue;
                    }
                    const auto restored = project(source.at(i).toObject(), where);
                    if (!restored.isEmpty())
                    {
                        result.append(restored);
                    }
                }
                return result;
            }

            QJsonObject term(const QJsonObject &entry, const QString &path, bool metric)
            {
                const auto type = entry.value("type").toString(entry.contains("type") ? "" : "displacement");
                QJsonObject base{{"type", type}};
                if (!metric)
                {
                    base["weight"] = 1.;
                }
                if (type == "displacement")
                {
                    base["reference_point_name"] = "";
                    base["component"] = "";
                    base["step_name"] = "";
                    if (!metric)
                    {
                        base["direction"] = "target";
                        base["target"] = 0.;
                    }
                }
                else if (!metric && type == "workspace")
                {
                    base["kind"] = "workspace_plane";
                    base["reference_point_name"] = "";
                    base["inputs"] = QJsonArray{};
                    base["gauss_order"] = 2;
                    base["normalization"] = 1.;
                    base["case_names"] = QJsonArray{};
                }
                else if (type == (metric ? "custom" : "custom_loss"))
                {
                    base["body"] = "";
                }
                else
                {
                    skip(path, type);
                    return {};
                }
                auto result = mapping(entry, base, path, {"id", "name", "case_signature"});
                if (type == "workspace")
                {
                    result["inputs"] =
                        sequence(result.value("inputs"), path + ".inputs", [&](const auto &input, const auto &where)
                                 { return mapping(input, {{"parameters", QJsonArray{}}, {"upper", 0.}}, where); });
                }
                return result;
            }

            QJsonObject updater(const QJsonObject &entry, const QString &path, bool material)
            {
                const auto part = parts.value(entry["part_name"].toString());
                const auto count = part.isEmpty() ? total : static_cast<int>(surfaceTypes(part).size());
                const auto base = updaterDefaults(material, part);
                auto config = mapping(entry, base, path);
                const auto strategy = config.value("update_strategy").toObject();
                const auto name = strategy["type"].toString();
                const auto policyPath = path + ".update_strategy";
                if (!spec("strategy", {}).contains(name) || (material && name != "FixedUpdate"))
                {
                    skip(policyPath, name);
                    config["update_strategy"] = base["update_strategy"];
                }
                else
                {
                    const auto schema = updaterItem("strategy", name);
                    auto policy = mapping(strategy, schema, policyPath);
                    policy["params"] =
                        mapping(policy.value("params"), schema["params"].toObject(), policyPath + ".params");
                    config["update_strategy"] = policy;
                }
                const auto group = [&](const QString &key, const QString &family)
                {
                    const auto fallback = base[key].toArray().at(0)["type"].toString(
                        spec("ordered", family)["keys"].toArray().at(0).toString());
                    config[key] =
                        sequence(config.value(key), path + "." + key,
                                 [&](const QJsonObject &source, const QString &where) -> QJsonObject
                                 {
                                     const auto type = source.contains("type") ? source["type"].toString() : fallback;
                                     if (!spec(family, {}).contains(type))
                                     {
                                         skip(where, type);
                                         return {};
                                     }
                                     const auto schema = updaterItem(family, type, count);
                                     auto result = mapping(source, schema, where);
                                     auto params = mapping(result.value("params"), schema["params"].toObject(),
                                                           where + ".params");
                                     if (type == "Distance" && !material)
                                     {
                                         params["min_distance"] = distanceMatrix(params.value("min_distance"), count);
                                     }
                                     result["params"] = params;
                                     return result;
                                 });
                };
                group("objective_functions", "objective_term");
                group("constraints", "penalty_term");
                if (!material)
                {
                    group("symmetry_constraints", "surface_constraint");
                }
                return config;
            }

            QJsonObject readNode(const QJsonObject &source, const QString &path)
            {
                const auto kind = source["kind"].toString();
                auto result = mapping(
                    source, {{"kind", kind}, {"name", ""}, {"params", QJsonObject{}}, {"children", QJsonArray{}}},
                    path);
                const auto raw = result.value("params").toObject();
                const auto paramPath = path + ".params";
                const auto family = spec("ordered", kind)["keys"].toArray();
                const QString key = kind == "cad_operation" ? "operation_type" : "type";
                QString type;
                if (!family.isEmpty())
                {
                    type = raw.contains(key) ? raw[key].toString() : family.first().toString();
                    if (!family.contains(type))
                    {
                        skip(path, key + "=" + type);
                        return {};
                    }
                    if (!raw.contains(key))
                    {
                        missing(path, key + "=" + type);
                    }
                }
                auto schema = node(kind, result.value("name").toString(), type).value("params").toObject();
                QStringList optional;
                if (kind == "material")
                {
                    schema = defaults(kind, type, raw["material_model"].toString(), raw.contains("file"));
                    schema["type"] = type;
                    // Saved editor definitions may include coefficients from the other material laws.
                    for (const QJsonValue field : spec(kind, type)["fields"].toArray())
                    {
                        optional << field["key"].toString();
                    }
                }
                if (kind == "steps")
                {
                    schema["step_values"] = QJsonObject{{"load_case_1", QJsonObject{}}};
                    optional << "generated_by";
                }
                if (kind == "objective")
                {
                    schema = {};
                    optional << "objective_function" << "objective_terms" << "metrics_terms";
                }
                if (type == "StepImport")
                {
                    schema.remove("file");
                    optional << "file" << "data" << "filename";
                }
                // These fields have identical defaults in the kernel and can remain omitted on disk.
                if (!raw.contains("sensitivity"))
                {
                    schema.remove("sensitivity");
                }
                if (type == "ContactSelf" && !raw.contains("penalty_threshold_h"))
                {
                    schema.remove("penalty_threshold_h");
                }
                auto params = mapping(result.value("params"), schema, paramPath, optional);
                if (kind == "updater")
                {
                    for (const QString group : {"geometry", "materials"})
                    {
                        params[group] =
                            sequence(params.value(group), path + "." + group, [&](const auto &entry, const auto &where)
                                     { return updater(entry, where, group == "materials"); });
                    }
                }
                if (kind == "objective")
                {
                    for (const QString field : {"objective_terms", "metrics_terms"})
                    {
                        if (!params.contains(field))
                        {
                            continue;
                        }
                        params[field] =
                            sequence(params.value(field), path + "." + field, [&](const auto &entry, const auto &where)
                                     { return term(entry, where, field == "metrics_terms"); });
                    }
                }
                result["params"] = params;
                if (kind == "problem")
                {
                    return result;
                }
                QStringList allowed;
                if (kind == "geometry")
                {
                    allowed << "part";
                }
                if (kind == "loads")
                {
                    allowed << "fea_component";
                }
                if (kind == "materials")
                {
                    allowed << "material";
                }
                if (kind == "part")
                {
                    allowed << "instance";
                    if (type == "BoundaryPart" || type == "OffsetBoundaryPart")
                    {
                        allowed << "surface";
                    }
                    if (type == "CADPart")
                    {
                        allowed << "cad_operation";
                    }
                }
                const auto children = sequence(result.value("children"), path + ".children",
                                               [&](const QJsonObject &child, const QString &where) -> QJsonObject
                                               {
                                                   const auto category = child["kind"].toString();
                                                   if (!allowed.contains(category))
                                                   {
                                                       skip(where, category);
                                                       return {};
                                                   }
                                                   return readNode(child, where);
                                               });
                result["children"] = children;
                if (kind == "part")
                {
                    parts.insert(result.value("name").toString(), result);
                    total += surfaceTypes(result).size();
                }
                return result;
            }
        };
    }

    std::pair<QJsonObject, QStringList> importDocument(const QJsonObject &document, bool chinese)
    {
        Reader reader{chinese, {}, {}};
        auto result = reader.mapping(
            document, {{"label", "Untitled"}, {"result_folder", ".results/"}, {"root", node("problem", "Untitled")}},
            "document", {"quickstart"});
        auto root = result.value("root").toObject();
        if (root.value("kind") != "problem")
        {
            reader.missing("root", "kind=problem");
            root["kind"] = "problem";
        }
        root = reader.readNode(root, "root");
        // Resolve geometry before updater matrices even when the input sections were reordered.
        const auto present = root.value("children").toArray();
        if (!root.value("children").isArray())
        {
            reader.skip("root.children", chinese ? "应为列表" : "expected a list");
        }
        const auto path = [](int i) { return QString("root.children[%1]").arg(i); };
        QHash<QString, int> indices;
        for (int i = 0; i < present.size(); ++i)
        {
            const auto kind = present.at(i)["kind"].toString();
            if (!sections.contains(kind) || indices.contains(kind))
            {
                reader.skip(path(i), kind);
            }
            else
            {
                indices.insert(kind, i);
            }
        }
        QJsonArray children;
        const QStringList names{"Geometry", "", "Load steps", "", "Objective Function", "Solver", "Updater"};
        for (int i = 0; i < sections.size(); ++i)
        {
            const auto index = indices.value(sections[i], -1);
            if (index >= 0)
            {
                children.append(reader.readNode(present.at(index).toObject(), path(index)));
            }
            else
            {
                reader.missing("root", sections[i]);
                auto fallback = node(sections[i], names[i]);
                fallback["params"] = QJsonObject{};
                children.append(reader.readNode(fallback, "root." + sections[i]));
            }
        }
        root["children"] = children;
        result["root"] = root;
        return {result, reader.issues};
    }
}
