#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QStringList>

namespace morphopt::gui::definition
{
    /// Access the same task object for the editor, tree, source and asset browser.
    /// Paths use JSON Pointer escaping, including for user-defined load case names.
    QString child(const QString &path, QString key);
    QJsonValue get(QJsonValue value, const QString &path);
    QJsonObject put(QJsonObject document, const QString &path, const QJsonValue &value);
    QString section(const QJsonObject &document, const QString &kind);
    QJsonObject spec(const QString &family, const QString &type);
    QJsonObject defaults(const QString &family, const QString &type, const QString &model = {}, bool fromFile = false);
    QString typeName(const QJsonObject &node);
    QStringList targetPaths(const QJsonObject &document, bool material, const QString &current = {});
    QStringList surfaceTypes(const QJsonObject &part);
    QJsonValue distanceMatrix(const QJsonValue &value, int count);
    QJsonObject node(const QString &kind, const QString &name, const QString &type = {});
    QStringList names(const QJsonObject &document, const QString &family);
    inline const QStringList displacementComponents{"ux", "uy", "uz", "rx", "ry", "rz"};
    /// Names available in an objective expression, in default summation order.
    QStringList objectiveNames(const QJsonValue &params);
    /// Preview automatic metrics from variable references in the editor's text.
    QStringList objectiveMetrics(const QString &expression, const QStringList &names);
    struct BoundarySurface
    {
        QJsonObject params;
        QList<QJsonArray> poses;
    };
    bool hasEndCaps(const QJsonObject &params, const QString &base = {});
    /// Resolve a follower's geometry and end sets from the same source as the preview.
    QList<BoundarySurface> boundarySurfaces(const QJsonObject &part, const QJsonArray &updates);
    struct PartSets
    {
        QString name;
        QStringList nodes;
        QStringList surfaces;
        QStringList elements;
        QStringList forField(const QString &key) const;
    };
    /// Return the instance field owning a load selection, including the two sides of a contact.
    QString instanceField(const QString &setField);
    /// Read Abaqus part and set headers without loading mesh coordinates or connectivity.
    QList<PartSets> inpParts(const QString &path);
    PartSets partSets(const QJsonObject &part, const QString &base, int faceCount = 0, const QJsonArray &updates = {});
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
    /// Fill absent load components from the same schema as the case editor.
    QJsonArray loadDefaults(const QString &type, QJsonArray values = {});
    QJsonObject amplitudes(const QJsonObject &document);
    /// Reconcile loads with the sets registered by a boundary part after a geometry edit.
    QJsonObject syncBoundarySets(QJsonObject document, const QString &partPath, const QString &base);
    QJsonObject bindEditorState(const QJsonObject &document, QStringList &order);
    QJsonObject rename(const QJsonObject &document, const QString &family, const QString &before, const QString &after);
    /// Return a localized error for the workspace panel, model tree and launch checks.
    QString workspaceIssue(const QJsonObject &document, const QJsonValue &term, bool chinese);
    /// Keep the registration order of surviving cases and append new cases in model order.
    void syncStepOrder(QStringList &order, const QStringList &cases);
}
