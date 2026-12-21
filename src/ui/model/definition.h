#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace morphopt::ui::definition
{
    /// Access the same task object for the editor, tree, source and asset browser.
    /// Paths use JSON Pointer escaping, including for user-defined load case names.
    QString child(const QString &path, QString key);
    QJsonValue get(QJsonValue value, const QString &path);
    QJsonObject put(QJsonObject document, const QString &path, const QJsonValue &value);
    QString section(const QJsonObject &document, const QString &kind);
    QJsonObject spec(const QString &family, const QString &type);
    QJsonObject defaults(const QString &family, const QString &type, const QString &model = {});
    QString typeName(const QJsonObject &node);
    QJsonObject node(const QString &kind, const QString &name, const QString &type = {});
    QStringList names(const QJsonObject &document, const QString &family);
    struct PartSets
    {
        QString name;
        QStringList nodes;
        QStringList surfaces;
        QStringList elements;
    };
    /// Read Abaqus part and set headers without loading mesh coordinates or connectivity.
    QList<PartSets> inpParts(const QString &path);
    PartSets partSets(const QJsonObject &part, const QString &base, int faceCount = 0);
    QStringList liveOperations(const QJsonArray &children, int limit);
    QStringList devices();
    struct Callback
    {
        QString error;
        QString argument;
        QString indentation;
        int line = 0;
    };
    /// Inspect a Python objective without importing it. Line numbers start at one.
    Callback inspectCallback(const QString &source, const QString &function, int cursor = 0);
    QString numberText(double value);
    QJsonObject amplitudes(const QJsonObject &document);
    /// Update indexed symmetry references and pairwise distances after appending, moving, or removing a surface.
    QJsonObject remapSurfaces(QJsonObject document, const QString &partPath, int from = -1, int to = -1);
    QJsonObject removeComponentReferences(QJsonObject document, const QJsonObject &item);
    QJsonObject rename(const QJsonObject &document, const QString &family, const QString &before, const QString &after);
    /// Update workspace-owned load cases in the same boundary order as the kernel.
    QJsonObject generateCases(QJsonObject document, const QString &termPath);
}
