#pragma once

#include <QStringList>
#include <QVariantMap>
#include <functional>

namespace morphopt::ui
{
    /// Export one component's solved surfaces or updated material from an immutable run archive.
    struct ComponentExport
    {
        QString directory;
        int iteration;
        QVariantMap files;
        QStringList formats;
        double voxelSize = 0;
        double threshold = 0.5;

        /// Stage the complete selection before publishing any files in the requested folder.
        /// @param destination Output folder, including the selected component name.
        /// @param run Cancellable, synchronous kernel command. Throws on failure or cancellation.
        void write(const QString &destination, const std::function<void(const QStringList &)> &run) const;
    };
}
