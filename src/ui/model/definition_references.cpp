#include "definition.h"

#include <QRegularExpression>
#include <QSet>

namespace morphopt::ui::definition
{
    QJsonObject remapSurfaces(QJsonObject document, const QString &partPath, int from, int to)
    {
        const auto part = get(document, partPath);
        const auto children = part["children"].toArray();
        QStringList instances;
        int count = 0;
        for (const QJsonValue item : children)
        {
            if (item["kind"] == "instance")
            {
                instances << item["name"].toString();
            }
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
        if (from < 0 || to >= 0)
        {
            return document;
        }
        const auto loadsPath = section(document, "loads") + "/children";
        auto loads = get(document, loadsPath).toArray();
        const QRegularExpression surface(R"(^surface_(\d+)_(.+)$)");
        for (int i = 0; i < loads.size(); ++i)
        {
            auto params = loads.at(i)["params"].toObject();
            for (const QString &side : {"", "1", "2"})
            {
                if (!instances.contains(params.value("instance_name" + side).toString()))
                {
                    continue;
                }
                for (const QString &key : {"surface_name" + side, "set_nodes_name" + side})
                {
                    const auto text = params.value(key).toString();
                    if (text.startsWith("face_"))
                    {
                        params[key] = "";
                    }
                    const auto match = surface.match(text);
                    if (!match.hasMatch())
                    {
                        continue;
                    }
                    const auto mapped = remap(match.captured(1).toInt());
                    params[key] =
                        mapped < 0 ? QString() : "surface_" + QString::number(mapped) + "_" + match.captured(2);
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
