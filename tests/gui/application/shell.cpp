#include "application/run_dialog.h"
#include "application/kernel.h"
#include "main_window.h"
#include "postprocess/results_page.h"
#include "visualization/viewport.h"
#include "widgets/analysis_page.h"
#include "widgets/definition_editor.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QTreeWidget>
#include <QDir>
#include <QToolButton>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QRadioButton>
#include <QScopeGuard>
#include <QShortcut>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QSurfaceFormat>
#include <QTableWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QVTKOpenGLNativeWidget.h>

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace
{
    void check(bool ok, const QString &message)
    {
        if (!ok)
        {
            throw std::runtime_error(message.toStdString());
        }
    }
}

/// Exercise the same dialogs and asynchronous solver lifecycle as an interactive session.
/// @param argv Coarse bending definition, temporary output parent and optional --show.
/// @return Zero after validation, optimization, resume, branch, directory switching and stop.
int main(int argc, char **argv) try
{
    using namespace morphopt::gui;
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    const auto args = app.arguments();
    check(args.size() >= 3, "Expected a task and output parent");
    const bool show = args.contains("--show");
    const QString task = QFileInfo(args.at(1)).absoluteFilePath();
    const QDir output(QDir(args.at(2)).absolutePath());
    check(output.mkpath("."), "Cannot create the test output directory");
    QTemporaryDir scratch(output.filePath("desktop run-XXXXXX"));
    check(scratch.isValid(), "Cannot allocate the test workspace");
    const auto previous = QDir::currentPath();
    const auto restore = qScopeGuard([previous] { QDir::setCurrent(previous); });
    check(QDir::setCurrent(scratch.path()), "Cannot enter the temporary task directory");

    // Keep test-only preferences out of the user's desktop settings.
    QCoreApplication::setOrganizationName("MorphOptUI");
    QCoreApplication::setApplicationName("ui");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, scratch.path());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, scratch.path());
    QSettings settings;
    settings.setValue("language", "en-US");
    settings.setValue("run/device", "cpu");
    settings.setValue("run/workers", "cpu");
    settings.setValue("run/iterations", 1);
    MainWindow window;
    auto *editor = window.findChild<DefinitionEditor *>();
    auto *history = window.findChild<ResultsPage *>();
    auto *tabs = window.findChild<QTabBar *>("pages");
    auto *bar = window.findChild<QWidget *>("workspaces");
    auto *solver = window.findChild<QProcess *>(QString{}, Qt::FindDirectChildrenOnly);
    check(editor && history && tabs && tabs->count() == 2 && bar && solver, "Missing desktop workspaces");
    auto *options = history->findChild<QListWidget *>("observerOptions");
    auto *stack = history->findChild<QStackedWidget *>("observationPages");
    auto *console = window.findChild<QPlainTextEdit *>("console");
    auto *run = bar->findChild<QPushButton *>("primary");
    auto *stop = bar->findChild<QPushButton *>("stop");
    auto *issueCount = bar->findChild<QToolButton *>(QString{}, Qt::FindDirectChildrenOnly);
    QShortcut *validate = nullptr;
    for (auto *key : window.findChildren<QShortcut *>())
    {
        if (key->key() == QKeySequence("F7"))
        {
            validate = key;
        }
    }
    check(stack && options && console && run && stop && validate && issueCount, "Missing desktop controls");
    check(window.menuBar()->actions().size() == 3 && tabs->currentIndex() == 0 && !tabs->isTabEnabled(1),
          "Unexpected initial workspace navigation");
    check(issueCount->isEnabled() && !run->isEnabled(), "A blank task must show issues and disable Start");

    const auto render = [&](const QString &name)
    {
        if (!show)
        {
            return;
        }
        app.processEvents();
        check(window.grab().save(output.filePath(name + ".png")), "Could not capture " + name);
    };
    const auto verifyDefinition = [&]
    {
        check(tabs->currentIndex() == 0 && !editor->isModified(), "Expected an unmodified task");
        const auto issues = editor->issues();
        check(!issueCount->isEnabled() && issueCount->text() == "0 problems",
              "Stale task issue count: " + issueCount->text());
        check(issues.isEmpty(), "Unexpected task issues: " + issues.join("; "));
        check(run->isEnabled(), "A valid definition should enable Start");
    };
    const auto waitForSolver = [&](const QString &command, QProcess *process, QPlainTextEdit *log)
    {
        check(process->arguments().value(0) == command,
              "Unexpected solver arguments: " + process->arguments().join(' '));
        QEventLoop loop;
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(process, &QProcess::finished, &loop, &QEventLoop::quit);
        timeout.start(60000);
        if (process->state() != QProcess::NotRunning)
        {
            loop.exec();
        }
        check(process->state() == QProcess::NotRunning && process->exitStatus() == QProcess::NormalExit &&
                  process->exitCode() == 0,
              log->toPlainText() + "\n" + process->errorString());
        if (process == solver)
        {
            check(!run->isHidden() && stop->isHidden(), "Solver controls failed to reset");
        }
    };

    const auto checkRunning = [&]
    {
        check(solver->state() != QProcess::NotRunning && run->isHidden() && !stop->isHidden(),
              "Missing progress controls");
        check(solver->arguments().contains("cpu"), "Wrong device");
    };
    const auto resume = [&](bool branch)
    {
        bool accepted = false;
        const auto setupDialog = [&]
        {
            auto *modal = QApplication::activeModalWidget();
            auto *dialog = dynamic_cast<RunDialog *>(modal);
            if (!dialog)
            {
                if (modal)
                {
                    modal->close();
                }
                return;
            }
            auto *start = dialog->findChild<QPushButton *>("continue");
            auto *device = dialog->findChild<QComboBox *>();
            auto *fork = dialog->findChild<QCheckBox *>();
            const auto radios = dialog->findChildren<QRadioButton *>();
            const auto spins = dialog->findChildren<QSpinBox *>();
            if (!start || !device || !fork || radios.size() != 2 || spins.size() != 2 || !radios.first()->isChecked())
            {
                dialog->reject();
                return;
            }
            device->setCurrentText("cpu");
            spins.last()->setValue(1);
            if (branch)
            {
                radios.last()->click();
                spins.first()->setValue(1);
                fork->setChecked(true);
            }
            start->click();
            accepted = dialog->result() == QDialog::Accepted;
        };
        QTimer::singleShot(0, &window, setupDialog);
        run->click();
        check(accepted, "The resume dialog did not accept the task");
        checkRunning();
        const auto arguments = solver->arguments();
        if (branch)
        {
            const auto step = arguments.indexOf("--start-step");
            check(step >= 0 && arguments.value(step + 1) == "2" && arguments.contains("--keep-original"),
                  "Choosing iteration 1 did not branch at iteration 2");
        }
        else
        {
            check(!arguments.contains("--start-step"), "Unexpected step override on continue");
        }
        waitForSolver("resume", solver, console);
    };

    window.loadDefinition(task);
    const auto folder = QDir::cleanPath(editor->document()["result_folder"].toString());
    check(QDir::isRelativePath(folder) && !folder.startsWith(".."), "The fixture must write into the test workspace");
    check(editor->iterations() == 1 && editor->device() == "cpu" && editor->workers() == "cpu",
          "Run settings not applied");
    verifyDefinition();
    if (show)
    {
        window.show();
    }
    render("definition");
    validate->activated();
    waitForSolver("check", solver, console);
    check(console->toPlainText().contains("Task: " + editor->document()["label"].toString()),
          "Validation missed the task");
    run->click();
    checkRunning();
    waitForSolver("run", solver, console);
    const QString original = history->directory();
    auto components = options->findItems("Design variables", Qt::MatchExactly);
    check(components.size() == 1, "Expected a single design variables page");
    options->setCurrentItem(components.first());
    auto *viewport = stack->currentWidget()->findChild<Viewport *>();
    if (!viewport)
    {
        viewport = qobject_cast<Viewport *>(stack->currentWidget());
    }
    check(tabs->currentIndex() == 1 && original.startsWith(QFileInfo(scratch.path()).canonicalFilePath() + "/") &&
              history->iteration() == 1 && viewport && viewport->layerCount() > 0,
          "Missing first saved result");
    check(run->width() == stop->width(), "Continue and stop buttons must have the same width");
    for (auto *button : {run, stop})
    {
        const int required = button->fontMetrics().horizontalAdvance(button->text()) + 12;
        check(button->width() >= required,
              QString("%1 requires %2 px, got %3 px").arg(button->text()).arg(required).arg(button->width()));
    }
    render("initial-result");
    if (show)
    {
        const auto labels = bar->findChildren<QLabel *>();
        check(std::ranges::any_of(labels, [](QLabel *label) {
                  return label->property("toolbarContext").toBool() && label->text().endsWith("Iteration 1");
              }), "A long result name hid the iteration number");
    }

    auto *exportButton = history->findChild<QPushButton *>("exportHistory");
    check(exportButton && !exportButton->menu(), "Expected the history export dialog");
    bool exportTabs = false;
    QTimer::singleShot(0, &window,
                       [&]
                       {
                           if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                           {
                               auto *pages = dialog->findChild<QTabWidget *>();
                               if (pages && pages->count() == 3)
                               {
                                   pages->setCurrentIndex(1);
                                   pages->setCurrentIndex(2);
                                   exportTabs = pages->tabText(0).contains("GIF") && pages->tabText(2).contains("INP");
                               }
                               dialog->reject();
                           }
                       });
    exportButton->click();
    check(exportTabs && history->iteration() == 1, "History export changed the selected iteration or lost a tab");

    resume(false);
    check(history->directory() == original && history->lastIteration() == 2 && history->iteration() == 2,
          "Resume did not append the second iteration");
    check(options->currentItem()->text() == "Design variables" && viewport->layerCount() > 0,
          "Appending iterations discarded the design view");
    render("resumed-result");
    resume(true);
    const auto branch = history->directory();
    check(branch != original && history->lastIteration() == 2, "Keeping the original did not create a branch");
    check(window.openResult(original) && history->directory() == original && history->lastIteration() == 2,
          "Failed to reopen the original archive");
    check(!window.openResult(scratch.path()) && history->directory() == original,
          "Invalid path replaced a valid archive");
    check(window.openResult(branch) && history->directory() == branch, "Failed to switch archives");
    // Re-solve a selected load case in the independent analysis workspace.
    const QString resultPath = QDir(branch).filePath("log/femodel&results/result_load_case_2_iter_2.tres");
    const auto savedResult = [&]
    {
        QFile file(resultPath);
        check(file.open(QIODevice::ReadOnly), file.errorString());
        return file.readAll();
    };
    const auto before = savedResult();
    history->showCases();
    auto *analysis = qobject_cast<AnalysisPage *>(stack->currentWidget());
    check(analysis && tabs->currentIndex() == 1, "No integrated analysis workspace");
    auto *worker = analysis->findChild<QProcess *>(QString{}, Qt::FindDirectChildrenOnly);
    auto *log = analysis->findChild<QPlainTextEdit *>();
    auto *solve = analysis->findChild<QPushButton *>("solve");
    auto *loads = analysis->findChild<QTableWidget *>();
    auto *fieldView = analysis->findChild<Viewport *>();
    check(worker && log && solve && loads && fieldView, "Analysis controls are missing");
    const auto waitForArchive = [&]
    {
        check(worker->program() == desktopExecutable() && worker->arguments().value(1) == "analyze",
              "Saved field data should be read by the desktop");
        waitForSolver("--worker", worker, log);
    };
    waitForArchive();
    auto *cases = analysis->findChild<QTreeWidget *>("analysisCases");
    auto *fields = analysis->findChild<QComboBox *>("analysisField");
    check(fields && fields->count() == 18 && fields->findData("S_Mises") >= 0 &&
              fields->findData("strain_energy_density") >= 0,
          "Unexpected finite element fields: " + log->toPlainText());
    check(cases && cases->topLevelItemCount() == 2 && cases->currentItem() == cases->topLevelItem(0),
          "Missing archived load cases");
    cases->setCurrentItem(cases->topLevelItem(1));
    waitForArchive();
    check(cases->topLevelItem(0)->checkState(0) == Qt::Checked &&
              cases->topLevelItem(1)->checkState(0) == Qt::Unchecked,
          "Selecting an editable case changed the visible layers");
    fields->setCurrentIndex(fields->findData("S_Mises"));
    check(solve->isEnabled() && loads->rowCount() > 0 && fieldView->layerCount() > 0, "Missing solver data");
    auto *parameter = loads->cellWidget(0, 1)->findChild<QLineEdit *>();
    check(parameter, "Missing load editor");
    const auto edited = " " + parameter->text();
    parameter->setText(edited);
    parameter->textEdited(edited);
    check(!fields->isEnabled(), "Edited loads still expose stale results");
    analysis->setLanguage(true);
    check(loads->cellWidget(0, 1)->findChild<QLineEdit *>()->text() == edited && !fields->isEnabled(),
          "Changing language discarded unsolved edits");
    analysis->setLanguage(false);
    solve->click();
    check(worker->program() == kernelExecutable(), "A new equilibrium requires the optimization kernel");
    check(worker->state() != QProcess::NotRunning && !solve->isEnabled(), "Independent solve did not launch");
    waitForSolver("analyze", worker, log);
    check(fields->currentData() == "S_Mises" && cases->topLevelItemCount() == 3 &&
              cases->currentItem() == cases->topLevelItem(2) && fieldView->layerCount() == 1,
          "Missing the independent solution or active stress field");
    cases->topLevelItem(1)->setCheckState(0, Qt::Checked);
    check(fieldView->layerCount() == 2, "Overlaying two solutions failed");
    check(before == savedResult(), "Independent analysis modified the archived solution");
    render("analysis");

    auto *follow = history->findChild<QCheckBox *>("followLatest");
    follow->setChecked(false);
    const auto selected = cases->currentItem()->text(0);
    resume(false);
    check(history->directory() == branch && history->lastIteration() == 3 && history->iteration() == 2 &&
              !follow->isChecked() && stack->currentWidget() == analysis && cases->topLevelItemCount() == 3 &&
              cases->currentItem()->text(0) == selected && fieldView->layerCount() == 2 &&
              fields->currentData() == "S_Mises",
          "Appending to the current result discarded a pinned iteration, visible layers or a private solution");

    // A loaded result also restores its archived definition in the editor.
    tabs->setCurrentIndex(0);
    verifyDefinition();

    // Stop a separate run so a forceful cancellation cannot damage either completed archive.
    window.loadDefinition(task);
    run->click();
    checkRunning();
    check(solver->waitForStarted(5000), "The cancellable run never started");
    QTimer::singleShot(0, &window,
                       []
                       {
                           auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                           if (question && question->button(QMessageBox::Cancel))
                           {
                               question->button(QMessageBox::Cancel)->click();
                           }
                       });
    stop->click();
    checkRunning();
    QTimer::singleShot(0, &window,
                       []
                       {
                           auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                           if (question && question->button(QMessageBox::Yes))
                           {
                               question->button(QMessageBox::Yes)->click();
                           }
                       });
    stop->click();
    check(solver->state() == QProcess::NotRunning && console->toPlainText().contains("Stopped"),
          "Stop failed to release the solver process");
    check(window.openResult(original) && history->lastIteration() == 2, "Stopping a run affected the original archive");

    // External scripts run from their own directory and retain the current editor snapshot.
    const auto beforeScript = editor->document();
    check(QDir().mkpath("script folder/archive/log"), "Cannot prepare an external script");
    QFile script(QFileInfo("script folder/observe.py").absoluteFilePath());
    check(script.open(QIODevice::WriteOnly), "Cannot create an external script");
    script.write("from pathlib import Path\n"
                 "assert Path.cwd().resolve() == Path(__file__).resolve().parent\n"
                 "Path('archive/log/morphopt.log').write_text('Before the first step')\n"
                 "print('    nested detail')\n"
                 "print('progress 1\\rprogress 2')\n"
                 "print('Iter    loss   Total')\n"
                 "print('\\x1b[1AIter loss Total')\n"
                 "print('\\x1b[?25l   \\x1b[32mResult: archive\\x1b[0m\\x1b[?25h')\n");
    script.close();
    auto *fileMenu = window.menuBar()->actions().first()->menu();
    QAction *openScript = nullptr;
    for (auto *action : fileMenu->actions())
    {
        if (action->text().contains(".py"))
        {
            openScript = action;
        }
    }
    check(openScript && openScript->isEnabled(), "Missing script launcher");
    QTimer::singleShot(0, &window,
                       [&]
                       {
                           auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                           check(dialog, "Missing Python script picker");
                           dialog->selectFile(script.fileName());
                           static_cast<QDialog *>(dialog)->accept();
                       });
    openScript->trigger();
    check(!openScript->isEnabled(), "A second script could replace an active run");
    waitForSolver("-u", solver, console);
    const auto outputText = console->toPlainText();
    check(outputText.contains("    nested detail") && !outputText.contains("progress 1") &&
              outputText.contains("progress 2") && outputText.count("Total") == 1 && !outputText.contains('\x1b'),
          "External script output lost indentation or duplicated terminal redraws: " + outputText);
    check(history->directory() == QFileInfo("script folder/archive").canonicalFilePath() &&
              history->lastIteration() == 0,
          "The new script inherited iteration progress or resolved its result relative to the desktop");
    check(!run->isEnabled() && !run->isHidden() && editor->document() == beforeScript,
          "A script without a checkpoint must retain the definition and disable Continue");
    check(!window.openResult(scratch.path()) && editor->document() == beforeScript,
          "An invalid folder replaced the task");
}
catch (const std::exception &error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
