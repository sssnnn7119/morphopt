#pragma once

#include <QImage>
#include <QProcess>
#include <QTemporaryDir>

class QDialog;

namespace morphopt::gui
{
    /// Stream complete rendered frames to FFmpeg and publish only a finished animation.
    class Animation
    {
    public:
        /// Configure the encoder. The first frame determines the input dimensions.
        /// @param[in] file Destination MP4 or GIF path.
        /// @param[in] fps Frames per second.
        /// @param[in] transparent Reserve one GIF palette entry for the background.
        /// @param[in] progress Optional dialog whose cancellation stops the encoder.
        Animation(const QString &file, int fps, bool transparent = false, QDialog *progress = nullptr);
        ~Animation();
        /// Stream a rendered frame, including all visible overlays.
        /// @param[in] frame Full-resolution image with optional transparency.
        void append(const QImage &frame);
        /// Flush the encoder and atomically replace the destination on success.
        void finish();

    private:
        void start(QSize size);
        [[noreturn]] void fail();
        QTemporaryDir m_workspace;
        QProcess m_encoder;
        QString m_file;
        QSize m_size;
        int m_fps;
        bool m_transparent;
    };
}
