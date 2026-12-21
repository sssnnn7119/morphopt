#include "definition.h"

#include <QRegularExpression>
#include <QSet>

namespace morphopt::ui::definition
{
    CaseReferences caseReferences(const QJsonObject &document, const QString &termPath, const QString &name)
    {
        const auto objective = section(document, "objective");
        const auto variables = objective + "/params/objective_function/variables";
        const auto solver = section(document, "solver") + "/params/task_step_list";
        QStringList paths;
        for (const auto &id : get(document, variables).toObject().keys())
        {
            paths << child(variables, id);
        }
        for (const QString &group : {"objective_terms", "metrics_terms"})
        {
            const auto path = objective + "/params/" + group;
            // Erase from the end, preserving the paths of surviving array entries.
            for (int i = get(document, path).toArray().size() - 1; i >= 0; --i)
            {
                paths << child(path, QString::number(i));
            }
        }
        CaseReferences result;
        for (const auto &path : paths)
        {
            const auto term = get(document, path);
            QSet<QString> references;
            for (const auto &key : {"step", "step_name"})
            {
                if (term[key].isString())
                {
                    references.insert(term[key].toString());
                }
            }
            for (const auto &key : {"steps", "case_names"})
            {
                for (const auto &id : term[key].toArray())
                {
                    references.insert(id.toString());
                }
            }
            if (path == termPath || (!name.isEmpty() && references.contains(name)))
            {
                result.affected << path;
                result.candidates.unite(references);
                if (term["id"].isString())
                {
                    result.owners.insert(term["id"].toString());
                }
            }
            else
            {
                result.retained.unite(references);
                // A callback can read a case directly even if it is absent from its declared steps.
                if (term["type"] == "python" && term["source"].isString())
                {
                    const auto parsed = inspectCallback(term["source"].toString(), term["function"].toString());
                    for (const auto &literal : parsed.literals)
                    {
                        result.retained.insert(literal.value);
                    }
                }
            }
        }
        const auto groups = get(document, solver).toArray();
        for (const auto &group : groups)
        {
            for (const auto &item : group.toArray())
            {
                result.retained.insert(item.toString());
            }
        }
        return result;
    }

    QJsonObject remapSurfaces(QJsonObject document, const QString &partPath, int from, int to)
    {
        const auto part = get(document, partPath);
        const auto children = part["children"].toArray();
        int count = 0;
        for (const QJsonValue item : children)
        {
            if (item["kind"] == "surface")
            {
                ++count;
            }
        }
        // The caller already applied the edit. Map both the indices stored in
        // constraints and the two axes of a distance matrix in one operation.
        auto remap = [&](int index)
        {
            if (from < 0)
            {
                return index;
            }
            if (index == from)
            {
                return to;
            }
            if (to < 0)
            {
                return index > from ? index - 1 : index;
            }
            return index == to ? from : index;
        };
        const auto path = section(document, "updater") + "/params/geometry";
        auto configs = get(document, path).toArray();
        for (int i = 0; i < configs.size(); ++i)
        {
            auto cfg = configs.at(i).toObject();
            if (cfg.value("part_name") != part["name"])
            {
                continue;
            }
            QJsonArray rules;
            for (const QJsonValue entry : cfg.value("symmetry_constraints").toArray())
            {
                auto rule = entry.toObject();
                bool keep = true;
                for (const auto &key : {"surface_index", "related_surface_index"})
                {
                    if (!rule.value(key).isDouble())
                    {
                        continue;
                    }
                    const auto index = remap(rule.value(key).toInt());
                    if (index < 0)
                    {
                        keep = false;
                    }
                    rule[key] = index;
                }
                if (keep)
                {
                    rules.append(rule);
                }
            }
            cfg["symmetry_constraints"] = rules;
            auto penalties = cfg.value("constraints").toArray();
            for (int k = 0; k < penalties.size(); ++k)
            {
                if (penalties.at(k)["type"] != "Distance")
                {
                    continue;
                }
                const auto old = penalties.at(k)["params"]["min_distance"].toArray();
                QJsonArray matrix;
                auto source = [&](int newIndex)
                {
                    if (from < 0)
                    {
                        return newIndex;
                    }
                    if (to < 0)
                    {
                        return newIndex >= from ? newIndex + 1 : newIndex;
                    }
                    return remap(newIndex);
                };
                for (int r = 0; r < count; ++r)
                {
                    QJsonArray row;
                    for (int c = 0; c < count; ++c)
                    {
                        const auto value = old.at(source(r))[source(c)];
                        row.append(value.isUndefined() ? QJsonValue(2.5) : value);
                    }
                    matrix.append(row);
                }
                penalties[k] = put(penalties.at(k).toObject(), "/params/min_distance", matrix);
            }
            cfg["constraints"] = penalties;
            configs[i] = cfg;
        }
        if (!configs.isEmpty())
        {
            document = put(document, path, configs);
        }
        QList<int> oldToNew;
        const int previousCount = from < 0 ? count - 1 : to < 0 ? count + 1 : count;
        for (int i = 0; i < previousCount; ++i)
        {
            oldToNew.append(remap(i));
        }
        if (from < 0)
        {
            // An appended surface must never inherit a dangling reference to its index.
            oldToNew.append(-1);
        }
        return syncBoundarySets(document, partPath, oldToNew);
    }

    QJsonObject syncBoundarySets(QJsonObject document, const QString &partPath, const QList<int> &oldToNew)
    {
        const auto part = get(document, partPath).toObject();
        const auto updates = get(document, section(document, "updater") + "/params/geometry").toArray();
        const auto sets = partSets(part, {}, 0, updates);
        QSet<QString> instances;
        for (const QJsonValue item : part["children"].toArray())
        {
            if (item["kind"] == "instance")
            {
                instances.insert(item["name"].toString());
            }
        }
        const auto resolve = [&](const QString &key, QString name)
        {
            static const QRegularExpression surface(R"(^surface_(\d+)_(.+)$)");
            const auto match = surface.match(name);
            if (!oldToNew.isEmpty() && match.hasMatch())
            {
                const int mapped = oldToNew.value(match.captured(1).toInt(), -1);
                if (mapped < 0)
                {
                    return QStringLiteral("");
                }
                name = "surface_" + QString::number(mapped) + "_" + match.captured(2);
            }
            // The former first cavity may now be the exterior, which has no offset set.
            return sets.forField(key).contains(name) ? name : QStringLiteral("");
        };
        const auto display = part["params"]["exterior_surface"].toString();
        if (display != "surface_0_All")
        {
            const auto mapped = resolve("exterior_surface", display);
            document = put(document, partPath + "/params/exterior_surface",
                           mapped.isEmpty() ? QStringLiteral("surface_0_All") : mapped);
        }
        const auto loadsPath = section(document, "loads") + "/children";
        auto loads = get(document, loadsPath).toArray();
        for (int i = 0; i < loads.size(); ++i)
        {
            auto params = loads.at(i)["params"].toObject();
            for (const QString &key : params.keys())
            {
                const auto instance = instanceField(key);
                if (!instance.isEmpty() && instances.contains(params.value(instance).toString()))
                {
                    params[key] = resolve(key, params.value(key).toString());
                }
            }
            loads[i] = put(loads.at(i).toObject(), "/params", params);
        }
        return put(document, loadsPath, loads);
    }

    QJsonObject removeComponentReferences(QJsonObject document, const QJsonObject &item)
    {
        const auto kind = item["kind"].toString(), id = item["name"].toString();
        if (kind == "part" || kind == "material")
        {
            const auto path =
                section(document, "updater") + (kind == "part" ? "/params/geometry" : "/params/materials");
            auto configs = get(document, path).toArray();
            for (int i = configs.size() - 1; i >= 0; --i)
            {
                if (configs.at(i)[kind == "part" ? "part_name" : "material_name"] == id)
                {
                    configs.removeAt(i);
                }
            }
            document = put(document, path, configs);
        }
        if (kind == "part")
        {
            for (const QJsonValue entry : item["children"].toArray())
            {
                if (entry["kind"] == "instance")
                {
                    document = removeComponentReferences(document, entry.toObject());
                }
            }
            document = rename(document, "part", id, "");
        }
        if (kind == "instance" || (kind == "fea_component" && typeName(item) == "ReferencePoint"))
        {
            document = rename(document, kind, id, "");
        }
        if (kind != "fea_component")
        {
            return document;
        }
        const auto cases = section(document, "steps") + "/params/step_values";
        auto steps = get(document, cases).toObject();
        for (const auto &name : steps.keys())
        {
            auto row = steps.value(name).toObject();
            row.remove(id);
            steps[name] = row;
        }
        document = put(document, cases, steps);
        const auto obj = section(document, "objective") + "/params";
        auto filter = [&](const QJsonArray &entries)
        {
            QJsonArray kept;
            for (const QJsonValue value : entries)
            {
                if (value != id && value[0] != id)
                {
                    kept.append(value);
                }
            }
            return kept;
        };
        const auto jacobian = obj + "/jacobian_needed";
        if (get(document, jacobian).isArray())
        {
            document = put(document, jacobian, filter(get(document, jacobian).toArray()));
        }
        auto variables = obj + "/objective_function/variables";
        for (const auto &name : get(document, variables).toObject().keys())
        {
            const auto path = child(variables, name) + "/loads";
            if (get(document, path).isArray())
            {
                document = put(document, path, filter(get(document, path).toArray()));
            }
        }
        auto terms = get(document, obj + "/objective_terms").toArray();
        for (int i = 0; i < terms.size(); ++i)
        {
            if (terms.at(i)["type"] != "workspace")
            {
                continue;
            }
            QJsonArray kept;
            for (const QJsonValue entry : terms.at(i)["inputs"].toArray())
            {
                const auto filtered = filter(entry["parameters"].toArray());
                if (!filtered.isEmpty())
                {
                    kept.append(put(entry.toObject(), "/parameters", filtered));
                }
            }
            terms[i] = put(terms.at(i).toObject(), "/inputs", kept);
        }
        if (!terms.isEmpty())
        {
            document = put(document, obj + "/objective_terms", terms);
        }
        return document;
    }
}
