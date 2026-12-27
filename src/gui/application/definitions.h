#pragma once
#include <QJsonObject>
#include <QString>
#include <QStringList>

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

    enum class AssetScope
    {
        InitialDesign,
        All
    };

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
