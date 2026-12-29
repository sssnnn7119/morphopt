#pragma once

#include <QJsonObject>
#include <QString>

class QWidget;

namespace morphopt::gui
{
    /// Serialize only the local CAD/INP geometry, independently of the assembly pose.
    QByteArray previewRequest(const QJsonObject &part, const QString &baseDirectory);

    /// Replay a CAD feature tree or read a solid mesh in an isolated desktop worker.
    void runCadWorker(const QString &command, const QString &input, const QString &output);

    /// Run the same desktop preview as the live viewer for a user-requested asset or set.
    QJsonObject readPreview(const QByteArray &request);

    /// Prepare fixed CAD shells in the background and ask for their destination after conversion.
    /// @return A replacement BoundaryPart, or an empty object after either dialog was cancelled.
    QJsonObject convertCadInteractive(QWidget *parent, const QJsonObject &part, const QString &baseDirectory,
                                      bool chinese);

    /// Convert one solid into persistent fixed exterior and cavity STL surfaces.
    ///
    /// @param part A CADPart with ordered operations and optional instances.
    /// @param baseDirectory Base folder for referenced STEP files.
    /// @param assetDirectory Folder for the converted, content-addressed STL files.
    /// @return An equivalent BoundaryPart preserving the original instances.
    QJsonObject convertCad(const QJsonObject &part, const QString &baseDirectory, const QString &assetDirectory);
}
