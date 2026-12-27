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
    QStringList surfaceTypes(const QJsonObject &part);
    QJsonValue distanceMatrix(const QJsonValue &value, int count);
    QJsonObject updaterItem(const QString &family, const QString &type, int count = 0);
    QJsonObject updaterDefaults(bool material, const QJsonObject &part);
    inline const QStringList offsetPenalties{"InwardCurvatureRadius", "OffsetSurfaceMinThickness"};
    QStringList missingOffsetPenalties(const QJsonArray &terms);
    /// Adapt surface-indexed and offset-specific penalties to a new geometry target.
    QJsonArray retargetPenalties(QJsonArray terms, const QJsonObject &from, const QJsonObject &to);
    QJsonObject node(const QString &kind, const QString &name, const QString &type = {});
    QStringList names(const QJsonObject &document, const QString &family);
    inline const QStringList displacementComponents{"ux", "uy", "uz", "rx", "ry", "rz"};
    /// Names available in an objective expression, in default summation order.
    QStringList objectiveNames(const QJsonValue &params);
    /// Preview automatic metrics from variable references in the editor's text.
    QStringList objectiveMetrics(const QString &expression, const QStringList &names);
    /// Rename or clear only variable references, leaving function calls and numbers intact.
    void replaceObjectiveReference(QString &expression, const QString &before, const QString &after);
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
        struct Literal
        {
            QString value;
            qsizetype start;
            qsizetype end;
        };
        QList<Literal> literals;
    };
    /// Inspect a Python objective without importing it. Line numbers start at one.
    Callback inspectCallback(const QString &source, const QString &function, int cursor = 0);
    QString numberText(double value);
    /// Fill absent load components from the same schema as the case editor.
    QJsonArray loadDefaults(const QString &type, QJsonArray values = {});
    QJsonObject amplitudes(const QJsonObject &document);
    /// Reconcile loads with the sets registered by a boundary part after a geometry edit.
    QJsonObject syncBoundarySets(QJsonObject document, const QString &partPath, const QList<int> &oldToNew = {},
                                 const QString &base = {});
    /// Update indexed symmetry rules, distance matrices and set references after a surface edit.
    QJsonObject remapSurfaces(QJsonObject document, const QString &partPath, int from = -1, int to = -1,
                              const QString &base = {});
    QJsonObject removeComponentReferences(QJsonObject document, const QJsonObject &item);
    QJsonObject rename(const QJsonObject &document, const QString &family, const QString &before, const QString &after);
    struct CaseReferences
    {
        QStringList affected;
        QSet<QString> retained;
        QSet<QString> candidates;
        QSet<QString> owners;
    };
    /// Separate references of the edited terms from cases still used by other terms or solver groups.
    CaseReferences caseReferences(const QJsonObject &document, const QString &termPath, const QString &name = {});
    /// Return a localized error for the workspace panel, model tree and launch checks.
    QString workspaceIssue(const QJsonObject &document, const QJsonValue &term, bool chinese);
    /// Update workspace-owned load cases in the same boundary order as the kernel.
    QJsonObject generateCases(QJsonObject document, const QString &termPath);
}
