#pragma once
#include "model/task_io.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QStringList>
#include <QJsonObject>

namespace morphopt::gui::definition
{
    /// Convert at the Qt boundary. Preserve registration order on save with taskSource.
    inline Json fromQt(const auto &value)
    {
        const auto bytes = QJsonDocument(value).toJson(QJsonDocument::Compact);
        return Json::parse(bytes.begin(), bytes.end());
    }

    inline QStringList strings(const std::vector<std::string> &values)
    {
        QStringList items;
        for (const auto &value : values)
        {
            items.append(QString::fromStdString(value));
        }
        return items;
    }

    inline std::vector<std::string> toStrings(const QStringList &values)
    {
        std::vector<std::string> result;
        result.reserve(values.size());
        for (const auto &value : values)
        {
            result.push_back(value.toStdString());
        }
        return result;
    }

    inline QJsonObject toQt(const Json &value)
    {
        return QJsonDocument::fromJson(QByteArray::fromStdString(value.dump())).object();
    }
    inline QJsonArray toQtArray(const Json &value)
    {
        return QJsonDocument::fromJson(QByteArray::fromStdString(value.dump())).array();
    }

    /// Project an imported task onto the editable model schema.
    std::pair<QJsonObject, QStringList> importDocument(const QJsonObject &document, bool chinese);
}

namespace morphopt::gui
{
    struct TaskFile
    {
        QString path;
        QByteArray source;
        QJsonObject document;
    };

    /// Open a task without running user code.
    TaskFile readTask(const QString &path);
    struct DefinitionAsset
    {
        QString name;
        QString source;
        QString format;
        QByteArray content;
        QStringList references;
        QJsonObject node;
        QString relativePath() const { return "morphopt_assets/" + name; }
    };

    struct TaskBundle
    {
        QJsonObject document;
        QList<DefinitionAsset> assets;
    };

    using model::AssetScope;

    /// Collect linked files for the asset browser, normal saves or portable exports.
    TaskBundle collectAssets(const QJsonObject &document, const QString &base, const QString &destination = {},
                             AssetScope scope = AssetScope::All);
    /// Keep input field order, numeric types and load case order in the editable task.
    QByteArray taskSource(const QJsonObject &document, const QByteArray &original = {}, const QStringList &steps = {},
                          const QString &previewDirectory = {});
    /// Resolve task assets from a document's original base. With a destination, store relative paths.
    QJsonObject relocate(QJsonObject document, const QString &base, const QString &destination = {});
    /// Write JSON transactionally so a failed save leaves the old task intact.
    void writeJson(const QString &path, const QJsonObject &document, const QByteArray &original = {},
                   const QStringList &steps = {});
    /// Copy the selected assets alongside the task without overwriting unrelated files.
    QJsonObject exportTask(const QString &path, const QJsonObject &document, const QString &base,
                           const QByteArray &original = {}, const QStringList &steps = {},
                           AssetScope scope = AssetScope::All);
}
