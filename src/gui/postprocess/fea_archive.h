#pragma once

#include <QJsonObject>
#include <QStringList>
#include <array>
#include <map>
#include <vector>

namespace morphopt::gui::fea
{
    /// List the saved equilibria in their original order, excluding missing files.
    QStringList savedCases(const QString &folder, int iteration);

    /// Identify the archived inputs used for one visualization or table export.
    /// @param[in] request Model path and optional equilibrium path and case.
    /// @return Source paths, sizes and modification times for cache validation.
    QString sourceStamp(const QJsonObject &request);

    using Point = std::array<double, 3>;
    using Indices = std::vector<qint64>;
    using Values = std::vector<double>;
    template <class T> using Named = std::map<QString, T>;

    struct Material
    {
        QString type;
        std::vector<Values> parameters;
        Values weights;
        bool abaqusVolume = false;
    };

    struct Block
    {
        QString type;
        std::vector<Indices> rows;
        Named<Material> materials;
        Named<Indices> regions;
    };

    struct FaceGroup
    {
        QString block;
        Indices rows;
        qint64 face;
    };

    struct Part
    {
        std::vector<Point> nodes;
        int order;
        Named<Block> blocks;
        Named<Indices> sets;
        Named<std::vector<FaceGroup>> surfaces;
    };

    struct Instance
    {
        QString part;
        Point translation;
        Point rotation;
    };

    struct Load
    {
        QString type;
        QStringList targets;
        qint64 dof = 0;
    };

    struct Couple
    {
        QString instance, set, rp;
    };

    struct Boundary
    {
        QString instance, set, rp;
        Indices components;
    };

    struct Step
    {
        QString name;
        Named<Values> loads;
        QString parent;
    };

    struct Model
    {
        QByteArray hash;
        Named<Part> parts;
        Named<Instance> instances;
        Named<Point> points;
        Named<Load> loads;
        Named<Couple> couples;
        Named<Boundary> boundaries;
        std::vector<Step> steps;
    };

    /// Decode a TorchFEA model. Promote linear blocks for the assembled mesh when requested.
    Model readModel(const QString &path, bool promote = true);

    /// Load saved case amplitudes after checking their model identity.
    Step readStep(const QString &result, const QByteArray &hash);

    struct Equilibrium
    {
        Step step;
        Values gc;
    };

    /// Read a saved case and its independent coordinates.
    Equilibrium readEquilibrium(const QString &result, const QByteArray &hash);

    /// Recover the display mesh, loads and physical field tables of an archived equilibrium.
    void analyze(const QJsonObject &request, const QString &prefix);
}
