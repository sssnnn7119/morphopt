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

namespace morphopt::gui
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

    bool kernelAvailable()
    {
        const QFileInfo kernel(kernelExecutable());
        return kernel.isFile() && kernel.isExecutable();
    }

    QString missingTorchRuntime(const QString &output, int exitCode)
    {
        // Only match loader diagnostics. Solver tracebacks may contain the same library names.
        static const QRegularExpression missing(
            R"((?:error while loading shared libraries: |Error loading shared library |Library not loaded: |ImportError: |OSError: ))"
            R"((?:[^\r\n]*[/\\])?(?:lib)?(torchfea|(?:torch|c10)(?:_[\w.]+)?)\.(?:so(?:\.\d+)*|dylib|dll))"
            R"((?:\s*:\s*(?:cannot open shared object file|No such file)|[ \t]*(?:\r?\n|$)))"
            R"(|ModuleNotFoundError: No module named ['"](torch(?:fea)?)['"])",
            QRegularExpression::CaseInsensitiveOption);
        const auto match = missing.match(output);
        if (match.hasMatch())
        {
            return match.captured(match.lastCapturedIndex()).compare("torchfea", Qt::CaseInsensitive) == 0 ? "TorchFEA"
                                                                                                           : "Torch";
        }
#ifdef Q_OS_WIN
        // STATUS_DLL_NOT_FOUND carries no DLL name. Only attribute it to Torch
        // if the loader cannot find the main runtime on the kernel search path.
        if (static_cast<quint32>(exitCode) == 0xc0000135u)
        {
            auto paths = qEnvironmentVariable("PATH").split(';', Qt::SkipEmptyParts);
            paths.prepend(QFileInfo(kernelExecutable()).absolutePath());
            for (const auto &path : paths)
            {
                if (QFileInfo(QDir(path).filePath("torch.dll")).isFile())
                {
                    return {};
                }
            }
            return "Torch";
        }
#else
        Q_UNUSED(exitCode)
#endif
        return {};
    }

    void showTorchNotice(QWidget *parent, const QString &runtime, bool chinese)
    {
        const auto message = chinese ? QString("找不到 %1 运行库。") : QString("%1 runtime not found.");
        auto *notice =
            new QMessageBox(QMessageBox::Information, "MorphOpt", message.arg(runtime), QMessageBox::Ok, parent);
        notice->setModal(false);
        notice->setAttribute(Qt::WA_DeleteOnClose);
        notice->show();
    }

    QString desktopExecutable()
    {
        const auto path = qEnvironmentVariable("MORPHOPT_UI_EXECUTABLE");
        return path.isEmpty() ? QCoreApplication::applicationFilePath() : QFileInfo(path).absoluteFilePath();
    }

    QString kernelText(QByteArrayView output)
    {
        static const QRegularExpression ansi(R"(\x1b(?:\[[0-?]*[ -/]*[@-~]|[@-_]))");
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

    bool stopJob(QProcess *process, QString *error)
    {
        if (error)
        {
            error->clear();
        }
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
            const auto finished = cleanup.waitForFinished(10000);
            if (!finished || cleanup.exitStatus() != QProcess::NormalExit || cleanup.exitCode() != 0)
            {
                // The process may have exited between the confirmation and taskkill.
                if (process->waitForFinished(0) || process->state() == QProcess::NotRunning)
                {
                    return true;
                }
                if (error)
                {
                    *error = finished ? QString::fromLocal8Bit(cleanup.readAllStandardError()).trimmed()
                                      : cleanup.errorString();
                    if (error->isEmpty())
                    {
                        *error = QString::fromLocal8Bit(cleanup.readAllStandardOutput()).trimmed();
                    }
                }
                // Killing just the parent would leave the solver children running.
                return false;
            }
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
        if (process->state() != QProcess::NotRunning)
        {
            if (error)
            {
                *error = process->errorString();
            }
            return false;
        }
        return true;
    }

    void exportWithDesktop(QWidget *parent, const QStringList &arguments, bool chinese)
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
            if (success && !canceled && process->arguments().value(1) == "cad-step")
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
        process->start(desktopExecutable(), QStringList{"--worker"} + arguments);
    }
}
