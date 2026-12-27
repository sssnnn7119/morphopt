#pragma once
#include <QStringList>

class QWidget;
class QProcess;

namespace morphopt::gui
{
    /// Return the packaged sibling executable or an explicit developer override.
    QString kernelExecutable();

    /// Only optimization and a fresh finite element solve require the kernel.
    bool kernelAvailable();

    /// Recognize missing solver libraries without swallowing errors from a running model.
    QString missingTorchRuntime(const QString &output, int exitCode = 0);

    /// Show a non-blocking reminder while keeping the current task or result open.
    void showTorchNotice(QWidget *parent, const QString &runtime, bool chinese);

    /// Run background readers and converters in a copy of the desktop process.
    QString desktopExecutable();

    /// Decode UTF-8 process output and remove terminal cursor and color controls.
    QString kernelText(QByteArrayView output);

    /// Run the optimizer and its workers in a process group owned by the desktop.
    void configureJob(QProcess *process);
    /// Stop only this job, including a native kernel started from a user script.
    bool stopJob(QProcess *process, QString *error = nullptr);

    /// Export through a separate process with a cancellable progress dialog.
    void exportWithDesktop(QWidget *parent, const QStringList &arguments, bool chinese);
}
