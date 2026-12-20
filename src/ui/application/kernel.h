#pragma once
#include <QStringList>

class QWidget;
class QProcess;

namespace morphopt::ui
{
    /// Return the packaged sibling executable or an explicit developer override.
    QString kernelExecutable();

    /// Decode UTF-8 process output and remove terminal cursor and color controls.
    QString kernelText(QByteArrayView output);

    /// Run the optimizer and its workers in a process group owned by the desktop.
    void configureJob(QProcess *process);
    /// Stop only this job, including a native kernel started from a user script.
    bool stopJob(QProcess *process);

    /// Export through a separate process with a cancellable progress dialog.
    void exportWithKernel(QWidget *parent, const QStringList &arguments, bool chinese);
}
