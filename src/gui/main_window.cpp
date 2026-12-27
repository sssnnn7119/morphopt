#include "main_window.h"

#include "application/definitions.h"
#include "application/kernel.h"
#include "application/run_dialog.h"
#include "model/definition.h"
#include "model/loaders.h"
#include "postprocess/component_export.h"
#include "postprocess/fea_archive.h"
#include "postprocess/results_page.h"
#include "theme/fonts.h"
#include "visualization/cad.h"
#include "visualization/viewport.h"
#include "widgets/analysis_page.h"
#include "widgets/definition_editor.h"
#include "widgets/definition_quickstart.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QClipboard>
#include <QToolButton>
#include <QStyle>
#include <QTreeWidget>
#include <QShortcut>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QStyledItemDelegate>
#include <QDragEnterEvent>
#include <QDropEvent>
#include "widgets/file_dialogs.h"
#include <QJsonArray>
#include <QRegularExpression>
#include <QFormLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabBar>
#include <QTimer>
#include <QUrl>

namespace morphopt::gui
{
    MainWindow::MainWindow(QWidget *parent)
        : QMainWindow(parent), m_base(QDir::currentPath()),
          m_chinese(QSettings().value("language", "zh-CN").toString() == "zh-CN")
    {
        setAcceptDrops(true);
        resize(1500, 880);
        if (!m_inputs.isValid())
        {
            throw std::runtime_error("Cannot create the desktop workspace");
        }
        applyTheme();
        auto *central = new QWidget;
        auto *layout = new QVBoxLayout(central);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *bar = new QWidget;
        bar->setObjectName("workspaces");
        m_header = new QHBoxLayout(bar);
        m_header->setContentsMargins(0, 0, 0, 0);
        m_tabs = new QTabBar;
        m_tabs->setObjectName("pages");
        m_tabs->setProperty("workspaceNavigation", true);
        m_tabs->setExpanding(false);
        m_tabs->addTab("");
        m_tabs->addTab("");
        m_tabs->setTabEnabled(1, false);
        m_header->addWidget(m_tabs, 1);
        m_context = new QLabel;
        m_context->setProperty("toolbarContext", true);
        m_context->setProperty("textRole", "muted");
        m_context->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_header->addWidget(m_context, 1);
        m_status = new QLabel;
        m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_status->setProperty("textRole", "muted");
        m_header->addWidget(m_status, 1);
        m_issues = new QToolButton;
        m_issues->setObjectName("modelProblems");
        m_issues->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        m_issues->setIcon(style()->standardIcon(QStyle::SP_MessageBoxWarning));
        m_header->addWidget(m_issues);
        m_run = new QPushButton;
        m_run->setObjectName("primary");
        m_stop = new QPushButton;
        m_stop->setObjectName("stop");
        for (auto *button : {m_run, m_stop})
        {
            button->setProperty("actionRole", button == m_run ? "primary" : "danger");
            button->setProperty("buttonLayout", "prominent");
            m_header->addWidget(button);
        }
        layout->addWidget(bar);
        m_stack = new QStackedWidget;
        layout->addWidget(m_stack, 1);
        setCentralWidget(central);
        auto *definition = new QWidget;
        auto *definitionLayout = new QVBoxLayout(definition);
        definitionLayout->setContentsMargins(0, 0, 0, 0);
        m_editor = new DefinitionEditor;
        m_preview = new Viewport;
        m_editor->attachPreview(m_preview);
        definitionLayout->addWidget(m_editor, 1);
        m_hint = new QLabel;
        definitionLayout->addWidget(m_hint);
        m_definitions = new QStackedWidget;
        m_definitions->addWidget(definition);
        m_archivedSource = new QPlainTextEdit;
        m_archivedSource->setReadOnly(true);
        m_definitions->addWidget(m_archivedSource);
        m_stack->addWidget(m_definitions);

        auto *content = new QSplitter(Qt::Vertical);
        m_results = new ResultsPage;
        m_analysis = new AnalysisPage;
        m_results->setAnalysisPage(m_analysis);
        content->addWidget(m_results);
        auto *output = new QWidget;
        auto *outputLayout = new QVBoxLayout(output);
        outputLayout->setContentsMargins(0, 0, 0, 0);
        auto *heading = new QHBoxLayout;
        m_outputLabel = new QLabel;
        heading->addWidget(m_outputLabel);
        heading->addStretch();
        m_clear = new QPushButton;
        heading->addWidget(m_clear);
        outputLayout->addLayout(heading);
        m_console = new QPlainTextEdit;
        m_console->setObjectName("console");
        m_console->setReadOnly(true);
        m_console->setMaximumBlockCount(4000);
        m_console->setLineWrapMode(QPlainTextEdit::NoWrap);
        outputLayout->addWidget(m_console, 1);
        content->addWidget(output);
        content->setStretchFactor(0, 5);
        content->setStretchFactor(1, 1);
        content->setSizes({700, 180});
        m_stack->addWidget(content);
        // Adding labels to the layout can deliver events before the results page exists.
        m_context->installEventFilter(this);
        m_status->installEventFilter(this);
        connect(m_clear, &QPushButton::clicked, this,
                [this]
                {
                    m_console->clear();
                    m_consoleHeaders.clear();
                });
        m_process = new QProcess(this);
        configureJob(m_process);
        m_refresh = new QTimer(this);
        m_refresh->setSingleShot(true);
        connect(m_refresh, &QTimer::timeout, this, [this] { m_preview->showDefinition(m_editor->document(), m_base); });
        connect(m_editor, &DefinitionEditor::documentChanged, this,
                [this]
                {
                    m_refresh->start(175);
                    updateStatus();
                });
        connect(m_editor, &DefinitionEditor::selectionChanged, m_preview, &Viewport::selectObject);
        connect(m_editor, &DefinitionEditor::issuesChanged, this, &MainWindow::updateIssues);
        connect(m_editor, &DefinitionEditor::historyChanged, this, &MainWindow::updateStatus);
        connect(m_editor, &DefinitionEditor::convertCadRequested, this, &MainWindow::convertPart);
        connect(m_editor, &DefinitionEditor::exportCadRequested, this, &MainWindow::exportStep);
        connect(m_editor, &DefinitionEditor::partSetSelected, m_preview, &Viewport::showPartSet);
        connect(m_analysis, &AnalysisPage::busyChanged, this, &MainWindow::updateStatus);
        connect(m_issues, &QToolButton::clicked, this, &MainWindow::showIssues);
        connect(m_preview, &Viewport::facePicked, this,
                [this](const QString &face, const QString &part)
                {
                    m_hint->setText(face);
                    if (!face.isEmpty())
                    {
                        m_editor->selectName(face, part);
                    }
                });
        connect(m_tabs, &QTabBar::currentChanged, this,
                [this](int index)
                {
                    m_stack->setCurrentIndex(index);
                    updateStatus();
                });
        connect(m_results, &ResultsPage::selectionChanged, this, [this] { updateStatus(); });
        connect(m_results, &ResultsPage::analysisRequested, this, &MainWindow::showAnalysis);
        connect(m_run, &QPushButton::clicked, this,
                [this] { start(false, m_tabs->currentIndex() == 1 ? m_results->lastIteration() + 1 : 0); });
        connect(m_stop, &QPushButton::clicked, this, [this] { stop(); });
        connect(new QShortcut(QKeySequence("Ctrl+Shift+E"), this), &QShortcut::activated, this,
                &MainWindow::showTemplate);
        auto *check = new QShortcut(QKeySequence("F7"), this);
        connect(check, &QShortcut::activated, this, [this] { start(true); });
        connect(m_process, &QProcess::readyReadStandardOutput, this, [this] { processOutput(); });
        connect(m_process, &QProcess::stateChanged, this, [this] { updateStatus(); });
        connect(m_process, &QProcess::errorOccurred, this,
                [this](QProcess::ProcessError error)
                {
                    if (error == QProcess::FailedToStart)
                    {
                        if (const auto runtime = missingTorchRuntime(m_process->errorString()); !runtime.isEmpty())
                        {
                            showTorchNotice(this, runtime, m_chinese);
                            return;
                        }
                        m_console->appendPlainText(m_process->errorString());
                        statusBar()->showMessage(m_process->errorString());
                        updateStatus();
                    }
                });
        connect(m_process, &QProcess::finished, this,
                [this](int code, QProcess::ExitStatus exit)
                {
                    const bool success = code == 0 && exit == QProcess::NormalExit;
                    if (!success && !m_stopping)
                    {
                        m_partial += m_process->readAllStandardOutput();
                        if (const auto runtime = missingTorchRuntime(kernelText(m_partial), code); !runtime.isEmpty())
                        {
                            m_partial.clear();
                            m_startingTask.reset();
                            updateStatus();
                            showTorchNotice(this, runtime, m_chinese);
                            return;
                        }
                    }
                    processOutput(true);
                    if (!m_pendingResult.isEmpty())
                    {
                        openResult(m_pendingResult, false);
                        m_pendingResult.clear();
                    }
                    if (!m_checking)
                    {
                        m_results->refresh();
                    }
                    const auto msg = m_stopping
                                         ? text("Stopped", "已停止")
                                         : (success ? (m_checking ? text("Task validated", "任务检查通过")
                                                                  : text("Optimization finished", "优化已结束"))
                                                    : text("Process failed (%1)", "进程异常退出 (%1)").arg(code));
                    updateStatus();
                    if (!m_checking)
                    {
                        m_runStatus = msg;
                        if (m_stopping)
                        {
                            m_runStatus.clear();
                        }
                        else if (!success)
                        {
                            m_runStatus = text("Optimization failed (exit code %1). See run output",
                                               "优化失败（退出码 %1），详见运行输出")
                                              .arg(code);
                        }
                        updateStatus();
                    }
                    statusBar()->showMessage(msg, 20000);
                    if (!success && !m_stopping && (m_checking || m_results->lastIteration() == 0))
                    {
                        auto *warning = new QMessageBox(this);
                        warning->setAttribute(Qt::WA_DeleteOnClose);
                        warning->setIcon(QMessageBox::Warning);
                        warning->setWindowTitle(m_checking ? text("Validation failed", "任务检查失败")
                                                           : text("Optimization failed", "优化失败"));
                        warning->setTextFormat(Qt::PlainText);
                        const auto output = m_console->toPlainText().trimmed();
                        const auto lastLine = output.section('\n', -1);
                        warning->setText(lastLine.isEmpty() || lastLine.startsWith("morphopt ") ? msg : lastLine);
                        warning->setDetailedText(output);
                        warning->open();
                    }
                    m_console->appendPlainText(msg);
                });
        auto *poll = new QTimer(this);
        connect(poll, &QTimer::timeout, this,
                [this]
                {
                    if (!m_pendingResult.isEmpty() && openResult(m_pendingResult, false))
                    {
                        m_pendingResult.clear();
                    }
                });
        poll->start(500);
        language(m_chinese);
        m_preview->showDefinition(m_editor->document(), m_base);
        statusBar();
    }

    void MainWindow::setHeaderText(QLabel *label, const QString &value)
    {
        // Keep the iteration at the end of long run names visible.
        const auto mode = label == m_context ? Qt::ElideMiddle : Qt::ElideRight;
        label->setAccessibleName(value);
        label->setText(label->fontMetrics().elidedText(value, mode, label->contentsRect().width()));
    }

    bool MainWindow::eventFilter(QObject *object, QEvent *event)
    {
        if ((object == m_context || object == m_status) &&
            (event->type() == QEvent::Resize || event->type() == QEvent::FontChange))
        {
            auto *label = static_cast<QLabel *>(object);
            setHeaderText(label, label->accessibleName());
        }
        if (object == m_context && !m_results->directory().isEmpty())
        {
            const auto key = event->type() == QEvent::KeyPress ? static_cast<QKeyEvent *>(event)->key() : 0;
            if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space ||
                (event->type() == QEvent::MouseButtonRelease &&
                 static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton &&
                 m_context->rect().contains(static_cast<QMouseEvent *>(event)->position().toPoint())))
            {
                QApplication::clipboard()->setText(QDir::toNativeSeparators(m_results->directory()));
                statusBar()->showMessage(text("Result path copied", "结果路径已复制"), 3000);
                return true;
            }
        }
        return QMainWindow::eventFilter(object, event);
    }

    QString MainWindow::text(const char *en, const char *zh) const
    {
        return QString::fromUtf8(m_chinese ? zh : en);
    }

    void MainWindow::applyTheme()
    {
        QSettings settings;
        QFile sheet(":/theme/desktop.qss");
        QFile colors(":/theme/colors.json");
        if (!sheet.open(QIODevice::ReadOnly) || !colors.open(QIODevice::ReadOnly))
        {
            throw std::runtime_error("Missing desktop theme");
        }
        auto css = QString::fromUtf8(sheet.readAll());
        const auto themes = QJsonDocument::fromJson(colors.readAll()).object();
        const auto palette = themes[settings.value("theme", "dark") == "light" ? "light" : "dark"].toObject();
        for (auto it = palette.begin(); it != palette.end(); ++it)
        {
            css.replace("@" + it.key() + "@", it.value().toString());
        }
        qApp->setStyleSheet(css);
        applyFonts();
    }

    void MainWindow::language(bool chinese)
    {
        m_chinese = chinese;
        m_editor->setLanguage(chinese);
        m_results->setLanguage(chinese);
        m_preview->setLanguage(chinese);
        m_analysis->setLanguage(chinese);
        m_tabs->setTabText(0, text("Definition", "优化定义"));
        m_tabs->setTabText(1, text("Optimization process", "优化过程"));
        m_stop->setText(text("Stop optimization", "停止优化"));
        m_stop->setToolTip(text("Stop optimization and keep results and visualization. If a completed step is saved, "
                                "click Continue optimization to resume.",
                                "停止当前优化并保留结果和可视化；已有完整保存步骤时可直接点击继续优化。"));
        m_outputLabel->setText(text("Run output", "运行输出"));
        m_clear->setText(text("Clear", "清空"));
        m_console->setPlaceholderText(text("Standard output and errors from optimization tasks appear here.",
                                           "优化任务的标准输出和错误输出会显示在这里。"));
        buildMenus();
        updateIssues();
        updateStatus();
    }

    void MainWindow::buildMenus()
    {
        for (auto *action : menuBar()->actions())
        {
            if (auto *menu = action->menu())
            {
                menu->deleteLater();
            }
        }
        menuBar()->clear();
        menuBar()->setNativeMenuBar(false);
        auto *file = menuBar()->addMenu(text("File", "文件"));
        file->addAction(text("New", "新建"), QKeySequence::New, this,
                        [this]
                        {
                            if (!discard())
                            {
                                return;
                            }
                            m_base = QDir::currentPath();
                            m_path.clear();
                            m_archiveName.clear();
                            m_editor->setSourceOrder({});
                            m_editor->setDocument(DefinitionEditor::blankDocument(), m_base);
                            m_definitions->setCurrentIndex(0);
                            m_tabs->setCurrentIndex(0);
                            m_refresh->start(0);
                            updateStatus();
                        });
        file->addAction(text("Open .morph…", "打开 .morph…"), QKeySequence::Open, this,
                        [this]
                        {
                            choose(FileDialog::getOpenFileName(this, text("Open .morph…", "打开 .morph…"), m_base,
                                                               text("MorphOpt problem (*.morph);;All files (*)",
                                                                    "MorphOpt 问题 (*.morph);;所有文件 (*)")));
                        });
        file->addAction(text("Quickstart…", "快速开始…"), this,
                        [this]
                        {
                            if (!discard())
                            {
                                return;
                            }
                            auto doc = quickStart(this, m_chinese, m_editor->document().value("quickstart").toObject());
                            if (doc.isEmpty())
                            {
                                return;
                            }
                            m_base = QDir::currentPath();
                            m_path.clear();
                            m_archiveName.clear();
                            m_editor->setSourceOrder({});
                            m_editor->setDocument(doc, m_base);
                            m_definitions->setCurrentIndex(0);
                            m_tabs->setCurrentIndex(0);
                            m_refresh->start(0);
                            updateStatus();
                        });
        file->addSeparator();
        m_openResult = file->addAction(text("Open optimization result folder…", "打开优化结果目录…"), this,
                                       [this]
                                       {
                                           choose(FileDialog::getExistingDirectory(
                                               this, text("Open results", "打开优化结果目录"), m_results->directory()));
                                       });
        m_openScript = file->addAction(
            text("Start optimization from script (.py)…", "从脚本开始优化 (.py)…"), this,
            [this]
            {
                if (m_process->state() != QProcess::NotRunning || m_analysis->pinned())
                {
                    return;
                }
                const auto path = FileDialog::getOpenFileName(this, text("Select script", "选择运行脚本"), m_base,
                                                              text("Python script (*.py)", "Python 脚本 (*.py)"));
                if (path.isEmpty())
                {
                    return;
                }
#ifdef Q_OS_WIN
                const auto python = qEnvironmentVariable("MORPHOPT_PYTHON", "python.exe");
#else
                const auto python = qEnvironmentVariable("MORPHOPT_PYTHON", "python3");
#endif
                const QFileInfo file(path);
                launch(python, {"-u", file.absoluteFilePath()}, file.fileName(), false, false, file.absolutePath());
            });
        file->addSeparator();
        m_documentActions = {
            file->addAction(text("Save", "保存"), QKeySequence::Save, this, [this] { save(); }),
            file->addAction(text("Save as…", "另存为…"), QKeySequence::SaveAs, this, [this] { save(true); })};
        file->addSeparator();
        m_documentActions << file->addAction(text("Export runnable script folder…", "导出运行脚本目录…"), this,
                                             &MainWindow::exportScript);
        file->addSeparator();
        file->addAction(text("Exit", "退出"), QKeySequence::Quit, this, &QWidget::close);
        auto *settings = menuBar()->addMenu(text("Settings", "设置"));
        auto *locale = settings->addMenu(text("Language", "语言"));
        for (bool zh : {true, false})
        {
            auto *action = locale->addAction(zh ? "简体中文" : "English");
            action->setCheckable(true);
            action->setChecked(zh == m_chinese);
            connect(action, &QAction::triggered, this,
                    [this, zh]
                    {
                        QSettings().setValue("language", zh ? "zh-CN" : "en-US");
                        language(zh);
                    });
        }
        auto *themes = settings->addMenu(text("Appearance", "外观"));
        for (bool dark : {true, false})
        {
            auto *action = themes->addAction(dark ? text("Dark", "深色") : text("Light", "浅色"));
            action->setCheckable(true);
            action->setChecked(dark == (QSettings().value("theme", "dark") == "dark"));
            connect(action, &QAction::triggered, this,
                    [this, dark]
                    {
                        QSettings().setValue("theme", dark ? "dark" : "light");
                        applyTheme();
                        Viewport::refreshSettings();
                        buildMenus();
                        updateStatus();
                    });
        }
        themes->addSeparator();
        themes->addAction(text("Visualization", "可视化设置"), this,
                          [this] { Viewport::editSettings(this, m_chinese); });
        settings->addAction(text("Font settings", "字体设置"), this, [this]
                            {
                                editFonts(this, m_chinese);
                                updateStatus();
                            });
        auto *design = settings->addMenu(text("Design options", "设计选项"));
        design->addAction(
            text("Maximum history nodes…", "最大历史节点数…"), this,
            [this]
            {
                QSettings settings;
                bool ok = false;
                const auto count = QInputDialog::getInt(
                    this, text("Maximum history nodes…", "最大历史节点数…"),
                    text("Maximum history nodes (%1 currently retained, including the root and all branches):",
                         "最大历史节点数（当前共 %1 个，包括根节点和所有分支）：")
                        .arg(m_editor->historySize()),
                    settings.value("history/max_nodes", 100).toInt(), 1, 2147483647, 1, &ok);
                if (ok)
                {
                    m_editor->setHistoryLimit(count);
                }
            });
        auto *analysis = menuBar()->addMenu(text("Analysis", "分析"));
        m_startAction = analysis->addAction(text("Start optimization", "开始优化"), this, [this] { start(false); });
        m_feaAction = analysis->addAction(text("View FEA for selected iteration", "查看当前迭代有限元"), this,
                                          [this]
                                          {
                                              m_tabs->setCurrentIndex(1);
                                              m_results->showCases();
                                          });
        if (!m_exportStep)
        {
            m_exportStep = m_results->exportMenu()->addAction("", this, [this] { exportStep(); });
            m_exportInp = m_results->exportMenu()->addAction(
                "", this,
                [this]
                {
                    const auto path = m_results->directory() + "/log/femodel&results/femodel_" +
                                      QString::number(m_results->iteration()) + ".tfea";
                    if (!QFileInfo(path).isFile())
                    {
                        return;
                    }
                    const auto cases = fea::savedCases(QFileInfo(path).absolutePath(), m_results->iteration());
                    const auto selection =
                        cases.size() > 1
                            ? QInputDialog::getItem(this, "INP", text("Load case", "载荷工况"), cases, 0, false)
                            : cases.value(0, "--parts");
                    if (selection.isEmpty())
                    {
                        return;
                    }
                    const auto output = FileDialog::getSaveFileName(this, "INP", "model.inp", "Abaqus (*.inp)");
                    if (!output.isEmpty())
                    {
                        exportWithDesktop(this, {"inp", path, output, selection}, m_chinese);
                    }
                });
        }
        m_exportStep->setText(text("STEP surface…", "STEP 曲面…"));
        m_exportInp->setText(text("Finite element model (INP)…", "有限元模型 (INP)…"));
    }

    void MainWindow::showIssues()
    {
        const auto issues = m_editor->diagnostics();
        if (issues.isEmpty())
        {
            return;
        }
        auto *dialog = new QDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setObjectName("modelProblemsDialog");
        dialog->setWindowTitle(text("Model problems (%1)", "模型问题（%1）").arg(issues.size()));
        dialog->resize(860, 340);
        auto *layout = new QVBoxLayout(dialog);
        auto *list = new QTreeWidget;
        list->setProperty("problemList", true);
        list->setAlternatingRowColors(true);
        list->setWordWrap(true);
        list->setRootIsDecorated(false);
        class ProblemDelegate final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
            {
                auto size = QStyledItemDelegate::sizeHint(option, index);
                if (index.column() == 1)
                {
                    const auto width = static_cast<QTreeWidget *>(parent())->columnWidth(1);
                    const auto rect = option.fontMetrics.boundingRect({0, 0, qMax(1, width), 0}, Qt::TextWordWrap,
                                                                      index.data().toString());
                    size.setHeight(qMax(size.height(), rect.height()));
                }
                return size;
            }
        };
        list->setItemDelegate(new ProblemDelegate(list));
        list->setHeaderLabels({text("Location", "位置"), text("Problem and suggested correction", "问题与修改建议")});
        list->header()->setSectionResizeMode(0, QHeaderView::Interactive);
        list->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        list->setColumnWidth(0, 230);
        for (const auto &[path, message] : issues)
        {
            auto name = m_editor->titleFor(path);
            if (name.isEmpty())
            {
                name = text("Model", "模型");
            }
            auto *item = new QTreeWidgetItem(list, {name, message});
            item->setData(0, Qt::UserRole, path);
            item->setToolTip(0, name);
            item->setToolTip(1, message);
        }
        list->setCurrentItem(list->topLevelItem(0));
        const auto locate = [this, dialog](QTreeWidgetItem *item)
        {
            const auto path = item->data(0, Qt::UserRole).toString();
            dialog->accept();
            m_editor->selectPath(path);
        };
        connect(list, &QTreeWidget::itemClicked, dialog, locate);
        connect(list, &QTreeWidget::itemActivated, dialog, locate);
        layout->addWidget(list);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        buttons->button(QDialogButtonBox::Close)->setText(text("Close", "关闭"));
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        layout->addWidget(buttons);
        dialog->open();
    }
    void MainWindow::convertPart(const QString &name)
    {
        const auto doc = m_editor->document();
        const auto parts = definition::get(doc, definition::section(doc, "geometry") + "/children").toArray();
        for (int i = 0; i < parts.size(); ++i)
        {
            const auto node = parts.at(i).toObject();
            if (node["name"] != name || node["params"]["type"] != "CADPart")
            {
                continue;
            }
            try
            {
                const auto part = convertCadInteractive(this, node, m_base, m_chinese);
                if (!part.isEmpty() && m_editor->document() == doc)
                {
                    m_editor->replacePart(i, part);
                }
            }
            catch (const std::exception &error)
            {
                QMessageBox::warning(this, text("Convert to BoundaryPart", "转换为 BoundaryPart"),
                                     QString::fromUtf8(error.what()));
            }
            return;
        }
    }

    void MainWindow::updateIssues()
    {
        const auto issues = m_editor->issues();
        auto caption = text("%1 problems", "%1 个问题").arg(issues.size());
        if (!issues.isEmpty())
        {
            caption.prepend(m_issues->fontMetrics().elidedText(issues.first(), Qt::ElideRight, 320) + "  ·  ");
        }
        m_issues->setText(caption);
        m_issues->setEnabled(!issues.isEmpty());
        m_issues->setToolTip(issues.isEmpty() ? QString()
                                              : issues.first() + "\n" +
                                                    text("Click to locate problems in the model tree.",
                                                         "点击查看全部问题并定位到模型树节点。"));
        updateStatus();
    }

    void MainWindow::updateStatus()
    {
        const bool results = m_tabs->currentIndex() == 1;
        const bool editing = !results && m_definitions->currentIndex() == 0;
        const bool running = m_process->state() != QProcess::NotRunning;
        const auto directory = m_results->directory();
        const auto completed = m_results->iteration();
        m_header->setStretch(0, results ? 0 : 1);
        m_context->setVisible(results);
        m_status->setVisible(results);
        m_issues->setVisible(editing);
        const bool starting = running && m_startingTask.has_value();
        m_run->setVisible((editing && !starting) || (results && !running));
        const auto editable = m_definitions->currentIndex() == 0;
        const auto valid = !m_issues->isEnabled() && editable;
        const bool busy = running || m_analysis->pinned();
        const bool canCompute = kernelAvailable();
        const auto needsKernel =
            text("To run calculations, install the MorphOpt kernel beside the desktop app or set MORPHOPT_EXECUTABLE.",
                 "运行计算需要优化内核。请将 morphopt 放在桌面程序同目录，或设置 MORPHOPT_EXECUTABLE。");
        const int last = m_results->lastIteration();
        const auto tooltip =
            busy ? text("A job is still running. Stop it before changing the optimization source.",
                        "当前任务仍在运行，请先停止任务再切换优化来源。")
                 : (valid ? QString()
                          : text("Correct the definitions highlighted in red in the model tree before starting.",
                                 "请修正模型树中标红的定义错误后再开始优化。"));
        m_run->setEnabled(
            canCompute && !busy &&
            (results ? last > 0 && QFileInfo(directory + "/scripts/MAIN_SCRIPT_FOR_RESTART.morph").isFile() : valid));
        m_run->setText(results ? text("Continue optimization", "继续优化")
                               : (running ? text("Optimization running", "优化正在运行")
                                          : text("Start optimization", "开始优化")));
        const int actionWidth = qMax(m_run->sizeHint().width(), m_stop->sizeHint().width());
        m_run->setFixedWidth(actionWidth);
        m_stop->setFixedWidth(actionWidth);
        m_run->setToolTip(results ? text("Continue the current result from the last or a selected saved iteration.",
                                         "继续当前结果的优化，可选择从最后一步或指定迭代开始。")
                                  : tooltip);
        if (!canCompute)
        {
            m_run->setToolTip(needsKernel);
        }
        else if (results && !m_run->isEnabled())
        {
            m_run->setToolTip(text("No saved iteration is available to resume.", "暂无可续跑的已保存迭代。"));
        }
        m_stop->setVisible((results || starting) && running);
        if (m_startAction)
        {
            m_startAction->setEnabled(canCompute && !busy && valid);
            m_startAction->setToolTip(canCompute ? tooltip : needsKernel);
            m_openResult->setEnabled(!busy);
            m_openScript->setEnabled(canCompute && !busy);
            m_openScript->setToolTip(canCompute ? QString() : needsKernel);
            for (auto *action : m_documentActions)
            {
                action->setEnabled(editable);
            }
        }
        if (m_feaAction)
        {
            const auto available =
                completed > 0 &&
                QFileInfo(directory + "/log/femodel&results/femodel_" + QString::number(completed) + ".tfea").isFile();
            m_feaAction->setEnabled(available);
            m_exportInp->setEnabled(available);
        }
        const auto root = directory.isEmpty() ? m_taskLabel : QFileInfo(directory).fileName();
        setHeaderText(m_context, completed > 0 ? text("%1 · Iteration %2", "%1 · 迭代 %2").arg(root).arg(completed)
                                              : root);
        m_context->setToolTip(directory.isEmpty()
                                  ? text("The result directory has not been created yet.", "结果目录尚未生成。")
                                  : directory);
        m_context->setStatusTip(directory.isEmpty() ? m_context->toolTip()
                                                    : text("Click to copy the result path", "单击复制结果路径"));
        m_context->setAccessibleDescription(m_context->toolTip());
        m_context->setCursor(directory.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
        m_context->setFocusPolicy(directory.isEmpty() ? Qt::NoFocus : Qt::StrongFocus);
        auto status = m_runStatus;
        if (running)
        {
            if (last > 0)
            {
                status = text("Running · Step %1", "运行中 · 已完成 %1 步").arg(last);
            }
            else if (!m_process->workingDirectory().isEmpty())
            {
                status = text("Running script · Waiting for first result", "脚本运行中 · 等待首轮结果");
            }
            else
            {
                status = text("Running · Waiting for first result", "运行中 · 等待首轮结果");
            }
        }
        else if (status.isEmpty())
        {
            status = last > 0 ? text("Paused · Saved step %1", "已暂停 · 保存至第 %1 步").arg(last)
                              : text("Stopped · No completed iterations", "已停止 · 暂无已完成迭代");
        }
        setHeaderText(m_status, status);
        m_status->setToolTip(status);
        auto label = results ? root : (m_path.isEmpty() ? m_archiveName : QFileInfo(m_path).fileName());
        if (label.isEmpty())
        {
            label = text("Untitled", "未命名");
        }
        setWindowTitle(QString("MorphOpt — %1 · %2[*]")
                           .arg(results ? text("Iteration history", "迭代历史") : m_tabs->tabText(0), label));
        setWindowModified(m_editor->isModified());
    }

    QString MainWindow::description() const
    {
        if (m_tabs->currentIndex() == 1)
        {
            return QString("Result: %1\nIteration: %2").arg(m_results->directory()).arg(m_results->iteration());
        }
        return "Task: " + m_editor->document().value("label").toString();
    }

    void MainWindow::loadDefinition(const QString &path, bool archived)
    {
        setDefinition(readTask(path), archived);
    }

    void MainWindow::setDefinition(const TaskFile &input, bool archived)
    {
        const auto [task, notices] = definition::importDocument(input.document, m_chinese);
        const QFileInfo file(input.path);
        m_base = file.absolutePath();
        m_path = archived ? QString{} : file.absoluteFilePath();
        m_definitions->setCurrentIndex(0);
        m_archiveName.clear();
        m_editor->setSourceOrder(input.source);
        m_editor->setDocument(task, m_base);
        m_hint->clear();
        statusBar()->showMessage(text("Opened: %1", "已打开：%1").arg(task["label"].toString()), 4000);
        m_tabs->setCurrentIndex(0);
        m_refresh->stop();
        m_preview->showDefinition(task, m_base);
        updateStatus();
        if (!notices.isEmpty() && !QCoreApplication::arguments().contains("--check"))
        {
            auto *warning = new QMessageBox(
                QMessageBox::Warning, text("Imported with format differences", "已导入，存在格式差异"),
                text("Supported content was imported. Missing entries use defaults and unknown entries were ignored. "
                     "Review the %1 notices in the details before running.",
                     "已导入当前版本支持的内容。缺失项采用默认值，未知项已忽略。共有 %1 "
                     "项提示，详细信息可展开查看；请检查定义后再运行优化。")
                    .arg(notices.size()),
                QMessageBox::Ok, this);
            warning->setDetailedText(notices.join('\n'));
            warning->setAttribute(Qt::WA_DeleteOnClose);
            warning->open();
        }
    }

    bool MainWindow::openResult(const QString &path, bool loadTask)
    {
        if (loadTask && (m_process->state() != QProcess::NotRunning || m_analysis->pinned()))
        {
            return false;
        }
        const QFileInfo input(path);
        const QDir root = input.isFile() ? input.absoluteDir() : QDir(path);
        // A same-directory append reports the existing path again. Rebinding would discard
        // the active view, pinned iteration and private FEA solutions. A rewind replaces frames.
        if (!loadTask && m_appending && !m_results->directory().isEmpty() &&
            root.canonicalPath() == m_results->directory())
        {
            m_results->refresh();
            return true;
        }
        auto task = root.filePath("scripts/MAIN_SCRIPT_FOR_RESTART.morph");
        if (!QFileInfo(task).isFile())
        {
            task = root.filePath("MAIN_SCRIPT_FOR_RESTART.morph");
        }
        const bool hasTask = loadTask && QFileInfo(task).isFile();
        // Validate the replacement before clearing the previous result selection.
        const auto archive = hasTask ? readTask(task) : TaskFile{};
        if (!m_results->openDirectory(path))
        {
            return false;
        }
        m_runStatus.clear();
        if (loadTask)
        {
            m_runStatus = text("Result loaded", "结果已载入");
            const auto scripts = m_results->directory() + "/scripts/";
            m_console->clear();
            if (hasTask)
            {
                setDefinition(archive, true);
            }
            else
            {
                QFile script(scripts + "MAIN_SCRIPT_FOR_RESTART.py");
                m_editor->setSourceOrder({});
                m_editor->setDocument(DefinitionEditor::blankDocument(), QDir::currentPath());
                m_archivedSource->setPlainText(
                    script.open(QIODevice::ReadOnly)
                        ? QString::fromUtf8(script.readAll())
                        : text("This run has no archived definition.", "此结果目录仅包含计算结果，未保存任务定义。"));
                m_definitions->setCurrentIndex(1);
                m_path.clear();
            }
            m_archiveName = QFileInfo(m_results->directory()).fileName();
        }
        m_tabs->setTabEnabled(1, true);
        m_tabs->setCurrentIndex(1);
        updateStatus();
        return true;
    }

    void MainWindow::showAnalysis(const QString &directory, int iteration)
    {
        if (directory.isEmpty() || iteration < 1)
        {
            QMessageBox::information(this, "MorphOpt",
                                     text("Select a completed iteration first.", "请先选择已完成的迭代步。"));
            return;
        }
        if (!m_analysis->openIteration(directory, iteration))
        {
            statusBar()->showMessage(text("Analysis is busy or this step has no saved results.",
                                          "分析正在进行，或该步没有已保存的有限元结果。"),
                                     10000);
        }
    }

    void MainWindow::choose(const QString &path)
    {
        if (path.isEmpty())
        {
            return;
        }
        try
        {
            if (path.endsWith(".morph", Qt::CaseInsensitive))
            {
                if (discard())
                {
                    loadDefinition(path);
                }
            }
            else if (m_process->state() != QProcess::NotRunning || m_analysis->pinned() || !discard())
            {
                return;
            }
            else if (!openResult(path, true))
            {
                throw std::runtime_error(text("Invalid optimization directory", "无效的优化结果目录").toStdString());
            }
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(this, "MorphOpt", QString::fromUtf8(e.what()));
        }
    }

    void MainWindow::showTemplate()
    {
        if (!discard())
        {
            return;
        }
        const auto name =
            QInputDialog::getItem(this, text("Examples", "算例"), text("Task", "任务文件"),
                                  QDir(":/example").entryList({"*.morph"}, QDir::Files, QDir::Name), 0, false);
        if (name.isEmpty())
        {
            return;
        }
        try
        {
            const auto dir = m_inputs.filePath("examples");
            if (!QDir().mkpath(dir))
            {
                throw std::runtime_error("Cannot create example directory");
            }
            for (const auto &file : QDir(":/example").entryList(QDir::Files))
            {
                const auto target = QDir(dir).filePath(file);
                if (!QFile::exists(target) && !QFile::copy(":/example/" + file, target))
                {
                    throw std::runtime_error("Cannot extract example assets");
                }
            }
            loadDefinition(QDir(dir).filePath(name), true);
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(this, "MorphOpt", QString::fromUtf8(e.what()));
        }
    }

    bool MainWindow::save(bool saveAs, bool portable)
    {
        auto path = m_path;
        if (path.isEmpty() || saveAs)
        {
            path = FileDialog::getSaveFileName(
                this, text("Save task", "保存任务"),
                path.isEmpty() ? m_editor->document().value("label").toString() + ".morph" : path,
                text("MorphOpt problem (*.morph)", "MorphOpt 问题 (*.morph)"));
            if (path.isEmpty())
            {
                return false;
            }
            if (!path.endsWith(".morph", Qt::CaseInsensitive))
            {
                path += ".morph";
            }
        }
        try
        {
            const auto folder = QFileInfo(path).absolutePath();
            const bool temporary = m_base.startsWith(m_inputs.path() + "/");
            const auto scope = portable || temporary ? AssetScope::All : AssetScope::InitialDesign;
            const auto doc = exportTask(path, m_editor->document(), m_base, m_editor->sourceOrder(),
                                        m_editor->orderedSteps(), scope);
            m_path = path;
            m_base = folder;
            if ((portable || temporary) && doc != m_editor->document())
            {
                m_editor->setSourceOrder(taskSource(doc, m_editor->sourceOrder(), m_editor->orderedSteps()));
                m_editor->setDocument(doc, folder);
            }
            else
            {
                m_editor->setBaseDirectory(folder, doc);
                m_editor->markSaved();
            }
            updateStatus();
            return true;
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(this, "MorphOpt", QString::fromUtf8(e.what()));
            return false;
        }
    }

    void MainWindow::exportScript()
    {
        const auto task = m_editor->document();
        auto name = task.value("label").toString().trimmed();
        name.replace(QRegularExpression(R"([<>:"/\\|?*\x00-\x1f])"), "_");
        name.remove(QRegularExpression(R"(^[ .]+|[ .]+$)"));
        const auto base = m_path.isEmpty() ? QDir::current() : QFileInfo(m_path).absoluteDir();
        const auto destination =
            FileDialog::getSaveDirectory(this, text("Export runnable script folder", "导出运行脚本目录"),
                                         base.filePath(name.isEmpty() ? "Untitled" : name));
        if (destination.isEmpty())
        {
            return;
        }
        try
        {
            const QDir folder(destination);
            if (folder.exists() &&
                QMessageBox::question(
                    this, "MorphOpt",
                    text("Replace exported files in %1?", "覆盖 %1 中的同名导出文件？").arg(destination),
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            {
                return;
            }
            if (!folder.mkpath("."))
            {
                throw std::runtime_error(text("Could not create folder", "无法创建目录").toStdString());
            }
            const auto stem = folder.filePath(folder.dirName());
            exportTask(stem + ".morph", task, m_base, m_editor->sourceOrder(), m_editor->orderedSteps());
            QSaveFile out(stem + ".py");
            QJsonArray devices;
            for (const auto &worker : m_editor->workers().split(',', Qt::SkipEmptyParts))
            {
                devices.append(worker.trimmed());
            }
            const auto main = QJsonDocument(QJsonArray{m_editor->device()}).toJson(QJsonDocument::Compact);
            QByteArray code = "from pathlib import Path\n\nimport morphopt\n\n\n"
                              "if __name__ == \"__main__\":\n    task = Path(__file__).with_suffix(\".morph\")\n"
                              "    morphopt.run(task, device=" +
                              main.mid(1, main.size() - 2);
            if (!devices.isEmpty())
            {
                code += ", solver_devices=" + QJsonDocument(devices).toJson(QJsonDocument::Compact);
            }
            if (m_editor->iterations() > 0)
            {
                code += ", iterations=" + QByteArray::number(m_editor->iterations());
            }
            code += ")\n";
            if (!out.open(QIODevice::WriteOnly) || out.write(code) != code.size() || !out.commit())
            {
                throw std::runtime_error(out.errorString().toStdString());
            }
            statusBar()->showMessage(destination);
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(this, "MorphOpt", QString::fromUtf8(e.what()));
        }
    }

    void MainWindow::exportStep(const QString &name)
    {
        QStringList options;
        QMap<QString, QStringList> commands;
        const auto doc = m_editor->document();
        const auto path = definition::section(doc, "geometry") + "/children";
        for (const QJsonValue node : definition::get(doc, path).toArray())
        {
            if (node["params"]["type"] != "CADPart" || (!name.isEmpty() && node["name"] != name))
            {
                continue;
            }
            if (!name.isEmpty() && node["children"].toArray().isEmpty())
            {
                QMessageBox::information(
                    this, text("Export STEP…", "导出 STEP…"),
                    text("Add CAD features before exporting STEP geometry.", "请先添加 CAD 特征，再导出 STEP 几何。"));
                return;
            }
            const auto label = "CAD / " + node["name"].toString();
            options << label;
            commands[label] = {"cad-step", QString::fromUtf8(previewRequest(node.toObject(), m_base))};
        }
        if (name.isEmpty() && m_results->iteration() > 0)
        {
            for (const auto &file : surfaceCheckpoints(m_results->directory(), m_results->iteration()))
            {
                const auto label = file.dir().dirName() + " / " + file.fileName();
                options << label;
                commands[label] = {"step", file.filePath()};
            }
        }
        if (options.isEmpty())
        {
            QMessageBox::information(this, "STEP",
                                     text("Open a CAD part or a completed shape optimization first.",
                                          "请先打开 CAD 部件或已完成的形状优化。"));
            return;
        }
        const auto choice = !name.isEmpty()
                                ? options.first()
                                : QInputDialog::getItem(this, "STEP", text("Geometry", "几何"), options, 0, false);
        if (choice.isEmpty())
        {
            return;
        }
        const auto target =
            name.isEmpty()
                ? FileDialog::getSaveFileName(this, "STEP", "surface.step", "STEP (*.step *.stp)")
                : FileDialog::getSaveFileName(
                      this, text("Export STEP…", "导出 STEP…"),
                      QDir(m_cadDirectory.isEmpty() ? m_base : m_cadDirectory).filePath(name + ".stp"),
                      text("STEP geometry (*.stp);;STEP geometry (*.step)", "STEP 几何 (*.stp);;STEP 几何 (*.step)"));
        if (target.isEmpty())
        {
            return;
        }
        auto args = commands.value(choice);
        if (args.first() == "cad-step")
        {
            m_cadDirectory = QFileInfo(target).absolutePath();
            QFile source(m_inputs.filePath("cad.json"));
            const auto bytes = args.last().toUtf8();
            if (!source.open(QIODevice::WriteOnly) || source.write(bytes) != bytes.size())
            {
                QMessageBox::warning(this, "STEP", source.errorString());
                return;
            }
            args.last() = source.fileName();
        }
        exportWithDesktop(this, args << target, m_chinese);
    }

    void MainWindow::start(bool check, int fromStep)
    {
        if (m_process->state() != QProcess::NotRunning || m_analysis->pinned() ||
            (!fromStep && m_definitions->currentIndex() != 0))
        {
            return;
        }
        if (!kernelAvailable())
        {
            if (check)
            {
                updateIssues();
                if (m_issues->isEnabled())
                {
                    showIssues();
                }
                else
                {
                    statusBar()->showMessage(text("Local definition checks passed. Solver checks need the kernel.",
                                                  "本地定义检查通过。求解器检查需要优化内核。"),
                                             5000);
                }
            }
            return;
        }
        try
        {
            const auto doc = m_editor->document();
            QStringList args;
            if (fromStep)
            {
                RunDialog dialog(m_chinese, m_results->directory(), m_results->lastIteration(), this);
                if (dialog.exec() != QDialog::Accepted)
                {
                    return;
                }
                args = dialog.arguments();
                args.prepend(m_results->directory());
                args.prepend("resume");
            }
            else
            {
                if (!check)
                {
                    if (!m_editor->issues().isEmpty())
                    {
                        showIssues();
                        return;
                    }
                    const auto output = QDir("ui_runs").absoluteFilePath(doc["result_folder"].toString(".results"));
                    args << "--output" << output << "--device" << m_editor->device();
                    if (!m_editor->workers().isEmpty())
                    {
                        args << "--solver-devices" << m_editor->workers();
                    }
                    if (m_editor->iterations() > 0)
                    {
                        args << "--iterations" << QString::number(m_editor->iterations());
                    }
                }
                const auto input = m_inputs.filePath("current.morph");
                writeJson(input, relocate(doc, m_base), m_editor->sourceOrder(), m_editor->orderedSteps());
                args.prepend(input);
                args.prepend(check ? "check" : "run");
            }
            launch(kernelExecutable(), args, doc["label"].toString(), check, fromStep != 0);
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(this, "MorphOpt", QString::fromUtf8(e.what()));
        }
    }

    void MainWindow::launch(const QString &program, const QStringList &arguments, const QString &label, bool check,
                            bool resume, const QString &scriptFolder)
    {
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("PYTHONIOENCODING", "utf-8");
        if (!scriptFolder.isEmpty() && environment.contains("MORPHOPT_SCRIPT_LIBRARY_PATH"))
        {
#ifdef Q_OS_WIN
            const auto variable = QStringLiteral("PATH");
#elif defined(Q_OS_MACOS)
            const auto variable = QStringLiteral("DYLD_LIBRARY_PATH");
#else
            const auto variable = QStringLiteral("LD_LIBRARY_PATH");
#endif
            const auto previous = environment.value("MORPHOPT_SCRIPT_LIBRARY_PATH");
            if (previous.isEmpty())
            {
                environment.remove(variable);
            }
            else
            {
                environment.insert(variable, previous);
            }
        }
        environment.remove("MORPHOPT_SCRIPT_LIBRARY_PATH");
        m_process->setProcessEnvironment(environment);
        m_process->setWorkingDirectory(scriptFolder);
        m_partial.clear();
        m_pendingResult.clear();
        const auto step = arguments.indexOf("--start-step");
        m_appending = resume && !arguments.contains("--keep-original") &&
                      (step < 0 || arguments.value(step + 1).toInt() > m_results->lastIteration());
        m_stopping = false;
        m_checking = check;
        m_process->start(program, arguments);
        // Keep the previous archive active when the executable cannot be started.
        if (!m_process->waitForStarted(3000))
        {
            if (m_process->state() != QProcess::NotRunning)
            {
                stop(false);
            }
            return;
        }
        if (!check && !resume)
        {
            // A successful exec does not imply that the dynamic loader found Torch.
            // Keep the open archive until the kernel produces normal output.
            m_startingTask = label;
        }
        m_console->clear();
        m_consoleHeaders.clear();
        if (scriptFolder.isEmpty())
        {
            m_console->appendPlainText("morphopt " + arguments.join(' '));
        }
        updateStatus();
    }

    void MainWindow::processOutput(bool flush)
    {
        m_partial += m_process->readAllStandardOutput();
        // Keep startup diagnostics private until the exit status confirms a loader failure.
        if (!flush && (!m_partial.contains('\n') || ((m_partial.contains("torch") || m_partial.contains("c10")) &&
                                                     !missingTorchRuntime(kernelText(m_partial)).isEmpty())))
        {
            return;
        }
        if (m_startingTask)
        {
            m_taskLabel = *m_startingTask;
            m_startingTask.reset();
            if (!m_results->reset())
            {
                stop(false);
                return;
            }
            m_runStatus.clear();
            m_tabs->setTabEnabled(1, true);
            m_tabs->setCurrentIndex(1);
            updateStatus();
        }
        while (!m_partial.isEmpty())
        {
            auto end = m_partial.indexOf('\n');
            if (end < 0 && !flush)
            {
                break;
            }
            if (end < 0)
            {
                end = m_partial.size();
            }
            const auto raw = QByteArrayView(m_partial).first(end);
            auto line = kernelText(raw);
            // Preserve indentation, but keep only the final redraw of a line.
            if (line.endsWith('\r'))
            {
                line.chop(1);
            }
            line = line.section('\r', -1);
            static const QRegularExpression redraw(R"(\x1b\[[0-9;]*[ABEFG])");
            const bool moved = raw.contains('\x1b') && redraw.match(QString::fromUtf8(raw)).hasMatch();
            m_partial.remove(0, end + 1);
            if (line.isEmpty())
            {
                continue;
            }
            const auto message = line.trimmed();
            if (message.startsWith("iter", Qt::CaseInsensitive))
            {
                const auto key = message.simplified();
                const auto words = key.toLower().split(' ');
                if (words.size() >= 3 && words.first() == "iter" && words.contains("total"))
                {
                    if (moved && m_consoleHeaders.contains(key))
                    {
                        continue;
                    }
                    m_consoleHeaders.insert(key);
                }
            }
            m_console->appendPlainText(line);
            if (message.startsWith("Result: "))
            {
                m_pendingResult = QDir(m_process->workingDirectory()).absoluteFilePath(message.mid(8).trimmed());
            }
        }
    }

    bool MainWindow::stop(bool confirm)
    {
        if (m_process->state() == QProcess::NotRunning)
        {
            return true;
        }
        if (confirm && !m_checking &&
            QMessageBox::question(this, "MorphOpt",
                                  text("Stop optimization? You can resume from the last completed iteration.",
                                       "停止优化？后续可以从最后一个已保存的迭代步继续。"),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        {
            return false;
        }
        if (m_process->state() == QProcess::NotRunning)
        {
            return true;
        }
        m_stopping = true;
        QString error;
        if (stopJob(m_process, &error))
        {
            return true;
        }
        m_stopping = false;
        updateStatus();
        auto message = text("The task is still running. Try stopping it again.", "任务仍在运行，请再次尝试停止。");
        if (!error.isEmpty())
        {
            message += "\n" + error;
        }
        QMessageBox::warning(this, text("Stop failed", "停止任务失败"), message);
        return false;
    }

    bool MainWindow::discard()
    {
        if (!m_editor->isModified())
        {
            return true;
        }
        const auto action = QMessageBox::question(
            this, text("Save changes", "保存修改"),
            text("The definition is unsaved. Save changes first?", "当前定义尚未保存，是否先保存修改？"),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        return action == QMessageBox::Discard || (action == QMessageBox::Save && save());
    }

    void MainWindow::closeEvent(QCloseEvent *event)
    {
        const bool running = m_process->state() != QProcess::NotRunning || m_analysis->pinned();
        const auto prompt =
            running ? text("An optimization or finite element job is running. Quit and terminate running jobs?",
                           "优化或有限元任务仍在运行。退出将终止这些任务，是否继续？")
                    : text("Quit MorphOpt UI?", "确定要退出 MorphOpt UI 吗？");
        if (QMessageBox::question(this, text("Confirm exit", "退出确认"), prompt, QMessageBox::Yes | QMessageBox::No,
                                  QMessageBox::No) != QMessageBox::Yes ||
            !discard() || !stop(false))
        {
            event->ignore();
            return;
        }
        QMainWindow::closeEvent(event);
    }

    void MainWindow::dragEnterEvent(QDragEnterEvent *event)
    {
        if (event->mimeData()->hasUrls() && event->mimeData()->urls().first().isLocalFile())
        {
            event->acceptProposedAction();
        }
    }

    void MainWindow::dropEvent(QDropEvent *event)
    {
        if (!event->mimeData()->hasUrls())
        {
            return;
        }
        choose(event->mimeData()->urls().first().toLocalFile());
        event->acceptProposedAction();
    }
}
