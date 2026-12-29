#include "animation.h"
#include "application/kernel.h"

#include <QCoreApplication>
#include <QDialog>
#include <QFileInfo>
#include <QEventLoop>
#include <QSaveFile>
#include <QStandardPaths>
#include <stdexcept>

namespace morphopt::gui
{
    Animation::Animation(const QString &file, int fps, bool transparent, QDialog *progress)
        : m_file(file), m_fps(fps), m_transparent(transparent)
    {
        if (progress)
        {
            QObject::connect(progress, &QDialog::rejected, &m_encoder, &QProcess::kill);
        }
    }

    Animation::~Animation()
    {
        if (m_encoder.state() != QProcess::NotRunning)
        {
            m_encoder.kill();
            m_encoder.waitForFinished();
        }
    }

    void Animation::fail()
    {
        const auto message = kernelText(m_encoder.readAllStandardError()).trimmed();
        throw std::runtime_error(("FFmpeg: " + (message.isEmpty() ? m_encoder.errorString() : message)).toStdString());
    }

    void Animation::start(QSize size)
    {
        const auto executable =
            QStandardPaths::findExecutable("ffmpeg", {QFileInfo(desktopExecutable()).absolutePath()});
        if (executable.isEmpty())
        {
            throw std::runtime_error("Missing FFmpeg executable next to morphopt-ui");
        }
        if (!m_workspace.isValid())
        {
            throw std::runtime_error(m_workspace.errorString().toStdString());
        }
        QStringList args{"-hide_banner", "-loglevel", "error", "-nostdin", "-filter_threads", "2"};
        args << "-f" << "rawvideo" << "-pixel_format" << "rgba" << "-video_size"
             << QString("%1x%2").arg(size.width()).arg(size.height()) << "-framerate" << QString::number(m_fps)
             << "-i" << "pipe:0" << "-an";
        if (m_file.endsWith(".gif", Qt::CaseInsensitive))
        {
            // Quantize the model, annotations and legend together. A per-frame palette keeps memory
            // bounded even for long histories with changing ranges and camera views.
            const auto filter = QString("split[a][b];[a]palettegen=stats_mode=single:max_colors=256:"
                                        "reserve_transparent=%1[p];[b][p]paletteuse=new=1:dither=sierra2_4a")
                                    .arg(int(m_transparent));
            args << "-filter_complex_threads" << "2" << "-filter_complex" << filter << "-loop" << "0" << "-f" << "gif";
            if (m_transparent)
            {
                // Emit the full canvas so shrinking silhouettes also clear their old pixels.
                args << "-gifflags" << "-offsetting-transdiff";
            }
        }
        else
        {
            // H.264 with 4:2:0 chroma requires even dimensions. Preserve every source pixel.
            args << "-vf" << "pad=ceil(iw/2)*2:ceil(ih/2)*2" << "-c:v" << "libx264" << "-pix_fmt" << "yuv420p"
                 << "-preset" << "fast" << "-crf" << "15" << "-tune" << "zerolatency" << "-threads" << "4"
                 << "-movflags" << "+faststart" << "-f" << "mp4";
        }
        m_size = size;
        m_encoder.setWorkingDirectory(m_workspace.path());
        m_encoder.start(executable, args << "animation");
        if (!m_encoder.waitForStarted())
        {
            fail();
        }
    }

    void Animation::append(const QImage &frame)
    {
        if (frame.isNull() || (!m_size.isEmpty() && frame.size() != m_size))
        {
            throw std::runtime_error("Invalid animation frame size");
        }
        if (m_size.isEmpty())
        {
            start(frame.size());
        }
        const auto rgba = frame.convertToFormat(QImage::Format_RGBA8888);
        // Limit queued data to a few scanlines at a time and keep Cancel available during large frames.
        for (int y = 0; y < rgba.height(); ++y)
        {
            const auto bytes = rgba.width() * 4;
            if (m_encoder.write(reinterpret_cast<const char *>(rgba.constScanLine(y)), bytes) != bytes)
            {
                fail();
            }
            while (m_encoder.bytesToWrite() >= 1024 * 1024)
            {
                QCoreApplication::processEvents();
                if (m_encoder.state() == QProcess::NotRunning ||
                    (m_encoder.bytesToWrite() && !m_encoder.waitForBytesWritten(100) &&
                     m_encoder.error() != QProcess::Timedout))
                {
                    fail();
                }
            }
        }
    }

    void Animation::finish()
    {
        QEventLoop loop;
        QObject::connect(&m_encoder, &QProcess::finished, &loop, &QEventLoop::quit);
        m_encoder.closeWriteChannel();
        if (m_encoder.state() != QProcess::NotRunning)
        {
            loop.exec();
        }
        if (m_encoder.exitStatus() != QProcess::NormalExit || m_encoder.exitCode() != 0)
        {
            fail();
        }

        QFile source(m_workspace.filePath("animation"));
        QSaveFile output(m_file);
        if (!source.open(QIODevice::ReadOnly) || source.size() == 0 || !output.open(QIODevice::WriteOnly))
        {
            throw std::runtime_error(("Cannot save animation to " + m_file).toStdString());
        }
        while (!source.atEnd())
        {
            const auto data = source.read(1024 * 1024);
            if (data.isEmpty() || output.write(data) != data.size())
            {
                throw std::runtime_error(("Failed to copy animation to " + m_file).toStdString());
            }
        }
        if (!output.commit())
        {
            throw std::runtime_error(output.errorString().toStdString());
        }
    }
}
