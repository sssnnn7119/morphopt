#include "main_window.h"

#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QCommandLineParser>
#include <QDial>
#include <QFileInfo>
#include <QLineEdit>
#include <QSlider>
#include <QSurfaceFormat>
#include <QUrl>
#include <QVTKOpenGLNativeWidget.h>
#include <QWheelEvent>
#include <cstdio>
#include <cstring>
#ifdef Q_OS_WIN
#include <windows.h>
#include <shobjidl.h>
#endif

namespace
{
    /// Scroll the surrounding panel without changing values under the mouse.
    class WheelInputFilter final : public QObject
    {
        bool eventFilter(QObject *object, QEvent *event) override
        {
            if (event->type() != QEvent::Wheel ||
                !(qobject_cast<QComboBox *>(object) || qobject_cast<QAbstractSpinBox *>(object) ||
                  qobject_cast<QSlider *>(object) || qobject_cast<QDial *>(object) ||
                  qobject_cast<QLineEdit *>(object)))
            {
                return false;
            }
            const auto *wheel = static_cast<QWheelEvent *>(event);
            for (auto *parent = object->parent(); parent; parent = parent->parent())
            {
                if (auto *area = qobject_cast<QAbstractScrollArea *>(parent))
                {
                    auto *viewport = area->viewport();
                    QWheelEvent forwarded(viewport->mapFromGlobal(wheel->globalPosition()), wheel->globalPosition(),
                                          wheel->pixelDelta(), wheel->angleDelta(), wheel->buttons(),
                                          wheel->modifiers(), wheel->phase(), wheel->inverted(), wheel->source(),
                                          wheel->pointingDevice());
                    QApplication::sendEvent(viewport, &forwarded);
                    if (forwarded.isAccepted())
                    {
                        break;
                    }
                }
            }
            return true;
        }
    };
}

/// Open a desktop workspace, optionally loading a task or an optimization directory.
int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0)
        {
            std::puts("Usage: morphopt-ui [TASK.morph | --result DIRECTORY] [--check]\n"
                      "  --result  Open an optimization archive in the results workspace.\n"
                      "  --check   Load the workspace, report its contents and exit.");
            return 0;
        }
        if (std::strcmp(argv[i], "--check") == 0 && !qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        {
            qputenv("QT_QPA_PLATFORM", "offscreen");
        }
    }
#ifdef Q_OS_WIN
    // Keep the taskbar identity stable across native and Python launchers.
    SetCurrentProcessExplicitAppUserModelID(L"MorphOpt.MorphOpt");
#endif
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    WheelInputFilter wheelFilter;
    app.installEventFilter(&wheelFilter);
    QCoreApplication::setOrganizationName("MorphOptUI");
    QCoreApplication::setApplicationName("ui");
    app.setWindowIcon(QIcon(":/assets/morphopt.svg"));
    QCommandLineParser parser;
    parser.addOption({"result", "Open an optimization result directory.", "directory"});
    parser.addOption({"check", "Check the workspace and exit."});
    parser.addPositionalArgument("task", "Task definition", "[TASK.morph]");
    parser.process(app);
    const auto args = parser.positionalArguments();
    if (args.size() > 1 || (parser.isSet("result") && !args.isEmpty()))
    {
        parser.showHelp(2);
    }
    try
    {
        morphopt::ui::MainWindow window;
        if (parser.isSet("result"))
        {
            QString path = parser.value("result");
            if (path.startsWith("file:"))
            {
                path = QUrl(path).toLocalFile();
            }
            const QFileInfo info(path);
            if (path.isEmpty() ||
                !window.openResult(info.isFile() && path.endsWith(".desktop") ? info.absolutePath() : path))
            {
                throw std::runtime_error(("Invalid optimization result directory: " + path).toStdString());
            }
        }
        else if (!args.isEmpty())
        {
            if (QFileInfo(args.first()).isDir())
            {
                if (!window.openResult(args.first()))
                {
                    throw std::runtime_error("Invalid optimization result directory");
                }
            }
            else
            {
                window.loadDefinition(args.first());
            }
        }
        if (parser.isSet("check"))
        {
            std::puts(window.description().toUtf8().constData());
            return 0;
        }
        window.show();
        return app.exec();
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "MorphOpt: %s\n", error.what());
        return 1;
    }
}
