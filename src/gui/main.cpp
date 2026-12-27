#include "main_window.h"
#include "model/quickstart.h"
#include "postprocess/component_export.h"
#include "postprocess/fea_archive.h"
#include "visualization/cad.h"

#include <QAbstractScrollArea>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QCommandLineParser>
#include <QDial>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QSlider>
#include <QScroller>
#include <QSurfaceFormat>
#include <QUrl>
#include <QVTKOpenGLNativeWidget.h>
#include <QWheelEvent>
#include <cstdio>
#include <cstring>
#include <stdexcept>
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

    /// Enable native touch scrolling for every scrollable widget in the application.
    class TouchScrollFilter final : public QObject
    {
        bool eventFilter(QObject *object, QEvent *event) override
        {
            if (event->type() == QEvent::Polish)
            {
                if (auto *area = qobject_cast<QAbstractScrollArea *>(object))
                {
                    QScroller::grabGesture(area->viewport(), QScroller::TouchGesture);
                }
            }
            return false;
        }
    };
}

/// Open a desktop workspace, optionally loading a task or an optimization directory.
int main(int argc, char **argv)
{
    // File readers and converters run without a display or a solver. A separate
    // process lets the window cancel a long operation, including Gmsh calls.
    if (argc >= 2 && std::strcmp(argv[1], "--worker") == 0)
    {
        QCoreApplication app(argc, argv);
        const auto args = app.arguments().mid(2);
        try
        {
            if (args.size() == 3 && args[0] == "quickstart")
            {
                const auto options = QJsonDocument::fromJson(args[2].toUtf8()).object();
                const auto task = morphopt::gui::definition::quickDocument(options, args[1] == "zh");
                const auto json = QJsonDocument(task).toJson(QJsonDocument::Compact);
                std::fwrite(json.constData(), 1, json.size(), stdout);
            }
            else if (args.size() == 3 && (args[0] == "preview" || args[0] == "cad-step"))
            {
                morphopt::gui::runCadWorker(args[0], args[1], args[2]);
            }
            else if (args.size() == 3 && args[0] == "analyze")
            {
                QFile file(args[1]);
                if (!file.open(QIODevice::ReadOnly))
                {
                    throw std::runtime_error(file.errorString().toStdString());
                }
                morphopt::gui::fea::analyze(QJsonDocument::fromJson(file.readAll()).object(), args[2]);
            }
            else if (args.size() >= 3 && (args[0] == "step" || args[0] == "sample" || args[0] == "inp"))
            {
                morphopt::gui::exportArchive(args);
            }
            else
            {
                throw std::invalid_argument("Invalid desktop worker request");
            }
            return 0;
        }
        catch (const std::exception &error)
        {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0)
        {
            std::puts("Usage: morphopt-ui [TASK.morph | --result DIRECTORY] [--check]\n"
                      "       morphopt-ui --worker step SURFACE.cpgeo|SURFACE.npz OUTPUT.step\n"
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
    // Child processes inherit this mode. Let the UI handle missing runtime DLLs.
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    // Keep the taskbar identity stable across native and Python launchers.
    SetCurrentProcessExplicitAppUserModelID(L"MorphOpt.MorphOpt");
#endif
#ifdef Q_OS_LINUX
    // Prefer native Wayland while preserving explicit QPA overrides and SSH X11 forwarding.
    if (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") && !qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
    {
        qputenv("QT_QPA_PLATFORM", "wayland;xcb");
    }
#endif
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    // Keep localized buttons and default actions on the same Qt dialog across platforms.
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    WheelInputFilter wheelFilter;
    app.installEventFilter(&wheelFilter);
    TouchScrollFilter touchScrollFilter;
    app.installEventFilter(&touchScrollFilter);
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
        morphopt::gui::MainWindow window;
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
