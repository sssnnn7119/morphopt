#pragma once

#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QStringList>
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>

namespace morphopt::gui
{
    enum class LayerKind
    {
        Surface,
        Wire,
        Net,
        MaterialRegion,
        Load,
        Field
    };

    /// One renderable object. Cell names are indexed before applying the instance pose.
    struct Layer
    {
        QString name;
        vtkSmartPointer<vtkPolyData> mesh;
        LayerKind kind = LayerKind::Surface;
        QColor color = QColor("#83b8d7");
        double opacity = 1.;
        QString part;
        QString instance;
        QStringList cellNames;
        QString field;
        QString label;
        QJsonObject load;
        vtkSmartPointer<vtkPolyData> accent;
        int cadFaceCount = 0;
        /// Only INP triangles belonging to multiple surface sets need extra names.
        QMap<qsizetype, QStringList> overlaps;

        bool hasFace(const QString &name) const;
    };

    struct Scene
    {
        QList<Layer> layers;
        QStringList cases;
        QStringList errors;
    };

    /// Build a single surface in its local coordinates for either asset or assembly preview.
    Layer boundarySurface(const QJsonObject &params, const QString &directory, int index);

    /// Local design domain before instance placement, excluding loads and material overlays.
    QJsonArray partBounds(const QJsonObject &part, const QString &baseDirectory,
                          const QMap<QString, Layer> &previews = {});

    /// Read part definitions, apply assembly transforms and attach named loads.
    Scene definitionScene(const QJsonObject &document, const QString &baseDirectory,
                          const QMap<QString, Layer> &previews, const QString &loadCase, const QString &partName = {});

    /// Load an archived design or the requested deformed assembly.
    Scene resultScene(const QString &runDirectory, int iteration, const QString &loadCase, double deformationScale,
                      const QMap<QString, double> &densityThresholds = {});

    /// Build a standalone mesh or finite-element field scene.
    Scene meshScene(const QString &filePath, const QString &scalarName, double scale = 1.);

    /// Decode the local CAD or INP triangle mesh returned by the desktop worker.
    Layer previewMesh(const QJsonObject &preview);

    /// Highlight the full named set or the exact combination of sets at a picked triangle.
    vtkSmartPointer<vtkPolyData> faceMesh(const Layer &layer, const QString &name, qsizetype pickedCell = -1);
}
