#include "application/kernel.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#include <QProgressDialog>
#include <QRegularExpression>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

namespace morphopt::ui
{
    QString kernelExecutable()
    {
        const auto overridePath = qEnvironmentVariable("MORPHOPT_EXECUTABLE");
        if (!overridePath.isEmpty())
        {
            return QFileInfo(overridePath).absoluteFilePath();
        }
        return QDir(QCoreApplication::applicationDirPath())
            .filePath(
#ifdef Q_OS_WIN
                "morphopt.exe"
#else
                "morphopt"
#endif
            );
    }

    QString kernelText(QByteArrayView output)
    {
        static const QRegularExpression ansi(R"(\x1b\[[0-9;]*[A-Za-z])");
        return QString::fromUtf8(output).remove(ansi);
    }

    void configureJob(QProcess *process)
    {
        process->setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_WIN
        process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args)
                                                   { args->flags |= CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW; });
#else
        process->setChildProcessModifier([] { ::setsid(); });
#endif
    }

    bool stopJob(QProcess *process)
    {
        if (process->state() == QProcess::NotRunning)
        {
            return true;
        }
        const auto id = process->processId();
#ifdef Q_OS_WIN
        if (id > 0)
        {
            QProcess cleanup;
            cleanup.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args)
                                                      { args->flags |= CREATE_NO_WINDOW; });
            cleanup.start("taskkill.exe", {"/PID", QString::number(id), "/T", "/F"});
            cleanup.waitForFinished(10000);
        }
#else
        if (id <= 0 || ::kill(-static_cast<pid_t>(id), SIGTERM) != 0)
        {
            process->terminate();
        }
#endif
        if (process->state() != QProcess::NotRunning && !process->waitForFinished(3000))
        {
#ifndef Q_OS_WIN
            if (id > 0)
            {
                ::kill(-static_cast<pid_t>(id), SIGKILL);
            }
#endif
            process->kill();
            process->waitForFinished(3000);
        }
        return process->state() == QProcess::NotRunning;
    }

    void exportWithKernel(QWidget *parent, const QStringList &arguments, bool chinese)
    {
        auto *progress = new QProgressDialog((chinese ? "正在导出 " : "Exporting ") + arguments.last(),
                                             chinese ? "取消" : "Cancel", 0, 0, parent);
        progress->setWindowModality(Qt::WindowModal);
        progress->setWindowTitle("MorphOpt");
        progress->setMinimumDuration(300);
        auto *process = new QProcess(progress);
        const auto finish = [parent, progress, process, chinese](bool success)
        {
            const bool canceled = progress->wasCanceled();
            progress->hide();
            if (!success && !canceled)
            {
                auto error = QString::fromUtf8(process->readAllStandardError()).trimmed();
                QMessageBox::warning(parent, "MorphOpt", error.isEmpty() ? process->errorString() : error);
            }
            if (success && !canceled && process->arguments().value(0) == "cad-step")
            {
                QMessageBox::information(parent, chinese ? "导出 STEP…" : "Export STEP…",
                                         QString(chinese ? "STEP 几何已导出至：\n%1" : "STEP geometry exported to:\n%1")
                                             .arg(process->arguments().last()));
            }
            progress->deleteLater();
        };
        QObject::connect(progress, &QProgressDialog::canceled, process, &QProcess::kill);
        QObject::connect(process, &QProcess::errorOccurred, progress,
                         [finish](QProcess::ProcessError error)
                         {
                             if (error == QProcess::FailedToStart)
                             {
                                 finish(false);
                             }
                         });
        QObject::connect(process, &QProcess::finished, progress, [finish](int code, QProcess::ExitStatus status)
                         { finish(code == 0 && status == QProcess::NormalExit); });
        progress->setValue(0);
        process->start(kernelExecutable(), arguments);
    }
}
