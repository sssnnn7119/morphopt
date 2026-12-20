#pragma once

#include <QImage>
#include <QSaveFile>

namespace morphopt::ui
{
    /// Write one animation incrementally and publish the file only after all frames succeeded.
    class Animation
    {
    public:
        explicit Animation(const QString &p_file);
        [[nodiscard]] bool append(const QImage &p_frame, int p_delayMs);
        [[nodiscard]] bool finish();

    private:
        QSaveFile m_file;
        QSize m_size;
    };
}
