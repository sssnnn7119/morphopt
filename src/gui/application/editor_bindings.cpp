#include "model/validation.h"
#include "application/editor_bindings.h"
#include "application/definitions.h"
#include "visualization/initial_design.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QLibrary>
#include <cmath>

namespace morphopt::gui::definition
{
    static PartSets qtSets(const model::PartSets &sets)
    {
        return {QString::fromStdString(sets.name), strings(sets.nodes), strings(sets.surfaces), strings(sets.elements)};
    }

    QList<PartSets> inpParts(const QString &path)
    {
        QList<PartSets> result;
        for (const auto &part : model::inp_parts(QFileInfo(path).filesystemAbsoluteFilePath()))
        {
            result.append(qtSets(part));
        }
        return result;
    }

    bool hasEndCaps(const QJsonObject &params, const QString &base)
    {
        return model::has_end_caps(fromQt(params), [&](const Json &) { return initialDesign(params, base).hasCaps; });
    }

    QList<BoundarySurface> boundarySurfaces(const QJsonObject &part, const QJsonArray &updates)
    {
        QList<BoundarySurface> surfaces;
        if (part.isEmpty())
        {
            return surfaces;
        }
        for (const auto &surface : model::boundary_surfaces(fromQt(part), fromQt(updates)))
        {
            BoundarySurface view{toQt(surface.params), {}};
            for (const auto &pose : surface.poses)
            {
                view.poses.append(toQtArray(pose));
            }
            surfaces.append(view);
        }
        return surfaces;
    }

    QString instanceField(const QString &setField)
    {
        return QString::fromStdString(model::instance_field(setField.toStdString()));
    }

    QStringList PartSets::forField(const QString &key) const
    {
        return key == "set_nodes_name" ? nodes : key.startsWith("element") ? elements : surfaces;
    }

    PartSets partSets(const QJsonObject &part, const QString &base, int faceCount, const QJsonArray &updates)
    {
        if (part.isEmpty())
        {
            return {};
        }
        return qtSets(model::part_sets(
            fromQt(part), fromQt(updates), faceCount,
            [&](const Json &p) { return initialDesign(toQt(p), base).hasCaps; }, QDir(base).filesystemAbsolutePath()));
    }

    QStringList liveOperations(const QJsonArray &children, int limit)
    {
        return strings(model::live_operations(fromQt(children), limit));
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
        const model::Objectives responses(fromQt(params.toObject()));
        for (const auto &[name, path] : responses.entries)
        {
            names.append(QString::fromStdString(name));
        }
        return names;
    }

    QStringList objectiveMetrics(const QString &expression, const QStringList &names)
    {
        return strings(model::expression_variables(expression.toStdString(), toStrings(names)));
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
        static const auto catalog = toQt(model::catalog());
        const auto group = catalog[family].toObject();
        return type.isEmpty() ? group : group[type].toObject();
    }

    QJsonObject defaults(const QString &family, const QString &type, const QString &model, bool fromFile)
    {
        if (family == "material")
        {
            auto values =
                model::material(type.toStdString(), model.isEmpty() ? "NeoHookeanLnJ" : model.toStdString(), fromFile);
            values.erase("type");
            return toQt(values);
        }
        return toQt(model::defaults(family.toStdString(), type.toStdString()));
    }

    QString typeName(const QJsonObject &node)
    {
        return node["params"]["type"].toString(node["params"]["operation_type"].toString(node["kind"].toString()));
    }

    QStringList targetPaths(const QJsonObject &document, bool material, const QString &current)
    {
        QStringList paths;
        for (const auto &candidate : model::updater_targets(fromQt(document), material, current.toStdString()))
        {
            paths.append(QString::fromStdString(candidate.to_string()));
        }
        return paths;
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
        const auto result = model::distance_matrix(fromQt(value.toArray()), count);
        return toQtArray(result);
    }

    QJsonObject node(const QString &kind, const QString &name, const QString &type)
    {
        return toQt(model::make_node(kind.toStdString(), type.toStdString(), name.toStdString()));
    }

    QStringList names(const QJsonObject &document, const QString &family)
    {
        return strings(model::names(fromQt(document), family == "case" ? "step" : family.toStdString()));
    }

    QJsonArray loadDefaults(const QString &type, QJsonArray values)
    {
        return toQtArray(model::load_defaults(type.toStdString(), fromQt(values)));
    }

    QJsonObject amplitudes(const QJsonObject &document)
    {
        return toQt(model::amplitudes(fromQt(document)));
    }

    // Rewrite declared references and exact load-case literals in inline callbacks only.
    QJsonObject rename(const QJsonObject &document, const QString &family, const QString &before, const QString &after)
    {
        if (before.isEmpty() || before == after)
        {
            return document;
        }
        auto task = fromQt(document);
        model::rename(task, family == "case" ? "step" : family.toStdString(), before.toStdString(),
                      after.toStdString());
        return toQt(task);
    }

    void syncStepOrder(QStringList &order, const QStringList &cases)
    {
        QSet<QString> added(order.begin(), order.end());
        const QSet<QString> available(cases.begin(), cases.end());
        order.removeIf([&](const auto &id) { return !available.contains(id); });
        for (const auto &id : cases)
        {
            if (!added.contains(id))
            {
                order.append(id);
            }
        }
    }

    QJsonObject bindEditorState(const QJsonObject &document, QStringList &order)
    {
        auto task = fromQt(document);
        model::sync_volume_blocks(task);
        // Qt sorts object keys. Retain the editor's ordering for surviving cases.
        syncStepOrder(order, strings(model::names(task, "step")));
        return toQt(task);
    }

    QString workspaceIssue(const QJsonObject &document, const QJsonValue &term, bool chinese)
    {
        return QString::fromStdString(model::workspace_issue(fromQt(document), fromQt(term.toObject()), chinese));
    }

    QJsonObject syncBoundarySets(QJsonObject document, const QString &partPath, const QString &base)
    {
        auto task = fromQt(document);
        model::sync_sets(task, task.at(model::Path(partPath.toStdString())),
                         [&](const Json &params) { return initialDesign(toQt(params), base).hasCaps; });
        return toQt(task);
    }
}
