#pragma once

#include <QFileInfo>
#include <QStringList>
#include <QVariantMap>
#include <functional>

namespace morphopt::gui
{
    /// Dispatch an isolated archive conversion in a desktop worker.
    /// @param args Command, input path, destination and command-specific options.
    void exportArchive(const QStringList &args);

    /// List the archived surfaces used for a solved iteration across all parts.
    /// @param directory Run directory.
    /// @param iteration One-based iteration displayed in the results workspace.
    /// @return CPGEO and B-spline checkpoints in part and file name order.
    [[nodiscard]] QFileInfoList surfaceCheckpoints(const QString &directory, int iteration);

    /// Export one component's solved surfaces or updated material from an immutable run archive.
    struct ComponentExport
    {
        QString directory;
        int iteration;
        QVariantMap files;
        QStringList formats;
        double voxelSize = 0;
        double threshold = 0.5;

        /// Locate the control surface used for the displayed solve.
        /// @param index Zero-based surface index in this part.
        /// @return The native checkpoint path, or an empty string for a mesh-only view.
        [[nodiscard]] QString surfaceCheckpoint(int index) const;

        /// Stage the complete selection before publishing any files in the requested folder.
        /// @param destination Output folder, including the selected component name.
        /// @param run Cancellable, synchronous desktop worker. Throws on failure or cancellation.
        void write(const QString &destination, const std::function<void(const QStringList &)> &run) const;
    };
}
