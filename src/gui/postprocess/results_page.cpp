#include "results_page.h"
#include "animation.h"
#include "component_export.h"
#include "history.h"
#include "history_export.h"
#include "history_plot.h"
#include "live_log.h"
#include "visualization/viewport.h"
#include "widgets/analysis_page.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include "widgets/file_dialogs.h"
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QCoreApplication>
#include <stdexcept>
#include <QPushButton>
#include <QSaveFile>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <QXmlStreamReader>

#include <algorithm>
#include <utility>

namespace morphopt::gui
{
    namespace
    {
        const QString restartTask = "scripts/MAIN_SCRIPT_FOR_RESTART.morph";
        const QString records = "log/history_record.csv";
        const QString models = "log/femodel&results";

        QString modelName(int p_step)
        {
            return QString("femodel_%1.tfea").arg(p_step);
        }
    }

    ResultsPage::ResultsPage(QWidget *p_parent) : QWidget(p_parent)
    {
        setObjectName("resultsPage");
        auto layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        m_warning = new QLabel;
        m_warning->setWordWrap(true);
        m_warning->hide();
        layout->addWidget(m_warning);

        auto split = new QSplitter;
        auto sidebar = new QWidget;
        auto side = new QVBoxLayout(sidebar);
        side->setContentsMargins(0, 0, 0, 0);
        m_options = new QListWidget;
        m_options->setObjectName("observerOptions");
        m_options->setMinimumWidth(210);
        side->addWidget(m_options, 1);
        m_iterations = new QGroupBox;
        m_iterations->setObjectName("historyControls");
        auto history = new QVBoxLayout(m_iterations);
        auto timeline = new QHBoxLayout;
        m_previous = new QPushButton("◀");
        m_next = new QPushButton("▶");
        m_previous->setObjectName("historyPrevious");
        m_next->setObjectName("historyNext");
        m_previous->setFixedWidth(30);
        m_next->setFixedWidth(30);
        m_slider = new QSlider(Qt::Horizontal);
        m_slider->setObjectName("historySlider");
        timeline->addWidget(m_previous);
        timeline->addWidget(m_slider, 1);
        timeline->addWidget(m_next);
        history->addLayout(timeline);
        m_step = new QLabel("0 / 0");
        m_step->setObjectName("historyIteration");
        m_step->setMinimumWidth(70);
        history->addWidget(m_step);
        m_follow = new QCheckBox;
        m_follow->setObjectName("followLatest");
        m_follow->setChecked(true);
        history->addWidget(m_follow);
        m_export = new QPushButton;
        m_export->setObjectName("exportHistory");
        history->addWidget(m_export);
        side->addWidget(m_iterations);
        split->addWidget(sidebar);

        m_stack = new QStackedWidget;
        m_stack->setObjectName("observationPages");
        auto metrics = new QWidget;
        auto panel = new QVBoxLayout(metrics);
        panel->setContentsMargins(0, 0, 0, 0);
        m_history = new History(this);
        m_table = new QTableView;
        m_table->setObjectName("resultHistory");
        m_table->setModel(m_history);
        m_table->setAlternatingRowColors(true);
        m_table->setWordWrap(false);
        m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        m_table->horizontalHeader()->setMinimumSectionSize(96);
        m_table->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
        panel->addWidget(m_table, 3);
        auto controls = new QHBoxLayout;
        m_curveLabel = new QLabel;
        controls->addWidget(m_curveLabel);
        m_curve = new QComboBox;
        m_curve->setObjectName("historyCurve");
        m_curve->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        controls->addWidget(m_curve, 1);
        panel->addLayout(controls);
        m_plot = new HistoryPlot(*m_history);
        panel->addWidget(m_plot, 2);
        m_stack->addWidget(metrics);
        m_log = new LiveLog(m_stack);
        m_stack->addWidget(m_log);
        auto design = new QSplitter;
        m_viewport = new Viewport;
        auto layers = new QScrollArea;
        layers->setWidgetResizable(true);
        layers->setWidget(m_viewport->layerControls());
        layers->widget()->show();
        design->addWidget(layers);
        design->addWidget(m_viewport);
        design->setStretchFactor(1, 1);
        design->setSizes({360, 850});
        m_stack->addWidget(design);
        split->addWidget(m_stack);
        split->setStretchFactor(1, 1);
        split->setSizes({230, 1214});
        layout->addWidget(split, 1);

        m_exportMenu = new QMenu(this);
        m_animation = m_exportMenu->addAction(QString(), this, &ResultsPage::exportAnimation);
        m_files = m_exportMenu->addMenu(QString());
        m_files->setObjectName("archivedFiles");
        m_csv = m_exportMenu->addAction(QString(), this, &ResultsPage::exportHistory);
        m_chart = m_exportMenu->addAction(QString(), this, &ResultsPage::exportChart);
        connect(m_export, &QPushButton::clicked, this, &ResultsPage::exportAnimation);
        m_export->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_export, &QPushButton::customContextMenuRequested, this,
                [this](QPoint point) { m_exportMenu->popup(m_export->mapToGlobal(point)); });
        connect(m_files, &QMenu::aboutToShow, this, &ResultsPage::fillArchiveMenu);
        connect(m_options, &QListWidget::currentRowChanged, this, &ResultsPage::displaySelection);
        connect(m_previous, &QPushButton::clicked, this, [this] { m_slider->setValue(m_slider->value() - 1); });
        connect(m_next, &QPushButton::clicked, this, [this] { m_slider->setValue(m_slider->value() + 1); });
        // Keep only the latest thumb position while a previous frame is being restored.
        auto scrub = new QTimer(m_slider);
        scrub->setInterval(16);
        const auto commit = [this, scrub]
        {
            scrub->stop();
            select(m_slider->value() - 1);
        };
        connect(scrub, &QTimer::timeout, this,
                [this, commit]
                {
                    auto *analysis = qobject_cast<AnalysisPage *>(m_analysis);
                    if (!analysis || !analysis->busy())
                    {
                        commit();
                    }
                });
        connect(m_slider, &QSlider::sliderReleased, this,
                [scrub, commit]
                {
                    if (scrub->isActive())
                    {
                        commit();
                    }
                });
        connect(m_slider, &QSlider::valueChanged, this,
                [this, scrub, commit]
                {
                    m_playback->stop();
                    if (m_slider->isSliderDown() && m_selection == "cases")
                    {
                        if (!scrub->isActive())
                        {
                            scrub->start();
                        }
                        return;
                    }
                    commit();
                });
        connect(m_follow, &QCheckBox::toggled, this,
                [this](bool checked)
                {
                    if (checked)
                    {
                        m_playback->stop();
                        select(m_history->rowCount() - 1);
                    }
                });
        connect(m_plot, &HistoryPlot::rowSelected, this,
                [this](int row)
                {
                    select(row);
                    m_table->setCurrentIndex(m_history->index(m_row, m_history->column(m_metric)));
                });
        connect(m_table, &QTableView::activated, this,
                [this](const QModelIndex &index)
                {
                    const auto curve = m_curve->findData(m_history->key(index.column()));
                    if (curve >= 0)
                    {
                        m_curve->setCurrentIndex(curve);
                    }
                    select(index.row());
                });
        connect(m_curve, &QComboBox::currentIndexChanged, this,
                [this]
                {
                    m_metric = m_curve->currentData().toString();
                    m_curve->setToolTip(m_curve->currentData(Qt::ToolTipRole).toString());
                    m_plot->setSelection(m_row, m_history->column(m_metric), m_chinese);
                });

        m_playback = new QTimer(this);
        m_playback->setInterval(400);
        connect(m_playback, &QTimer::timeout, this, [this] { select(m_row + 1); });
        auto toggle = new QShortcut(QKeySequence(Qt::Key_Space), m_viewport);
        toggle->setContext(Qt::WidgetWithChildrenShortcut);
        connect(toggle, &QShortcut::activated, this,
                [this]
                {
                    if (m_playback->isActive())
                    {
                        m_playback->stop();
                        return;
                    }
                    if (m_history->rowCount() > 1)
                    {
                        m_follow->setChecked(false);
                        if (m_row == m_history->rowCount() - 1)
                        {
                            select(0);
                        }
                        m_playback->start();
                    }
                });
        auto timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this,
                [this]
                {
                    if (isVisible())
                    {
                        refresh();
                    }
                });
        timer->start(1000);
        setLanguage(true);
    }

    void ResultsPage::setLanguage(bool p_chinese)
    {
        m_chinese = p_chinese;
        m_history->setLanguage(p_chinese);
        m_log->setLanguage(p_chinese);
        m_viewport->setLanguage(p_chinese);
        m_iterations->setTitle(p_chinese ? "迭代步" : "Iteration");
        m_curveLabel->setText(p_chinese ? "显示曲线" : "Display curve");
        m_previous->setToolTip(p_chinese ? "上一个迭代步" : "Previous iteration");
        m_next->setToolTip(p_chinese ? "下一个迭代步" : "Next iteration");
        m_previous->setAccessibleName(m_previous->toolTip());
        m_next->setAccessibleName(m_next->toolTip());
        m_slider->setAccessibleName(m_iterations->title());
        m_table->setToolTip(
            p_chinese ? "双击单元格或按回车键可选择迭代步并查看相应数值的曲线。"
                      : "Double-click a cell or press Enter to select its iteration and plot a numeric column.");
        m_export->setText(p_chinese ? "导出优化历史…" : "Export optimization history…");
        m_export->setToolTip(
            p_chinese ? "导出 MP4、GIF、可更新组件或 Abaqus INP。右键可导出指标表、曲线或当前步文件。"
                      : "Export MP4, GIF, design components or Abaqus INP files. Right-click to export the metrics "
                        "table, selected curve or saved files for this iteration.");
        m_follow->setText(p_chinese ? "自动跟踪最新" : "Follow latest");
        m_exportMenu->setTitle(m_export->text());
        m_csv->setText(p_chinese ? "优化指标表 (CSV)…" : "Metrics table (CSV)…");
        m_chart->setText(p_chinese ? "当前曲线 (PNG / SVG)…" : "Selected curve (PNG / SVG)…");
        m_animation->setText(p_chinese ? "迭代动画 (MP4 / GIF)…" : "Iteration animation (MP4 / GIF)…");
        m_files->setTitle(p_chinese ? "当前步的模型与结果" : "Current model and results");
        syncFields();
        syncOptions();
        displaySelection();
    }

    void ResultsPage::setAnalysisPage(QWidget *p_page)
    {
        m_analysis = p_page;
        m_stack->addWidget(p_page);
        if (auto *analysis = qobject_cast<AnalysisPage *>(p_page))
        {
            connect(analysis, &AnalysisPage::busyChanged, this,
                    [this](bool pinned)
                    {
                        m_pinned = pinned;
                        if (pinned)
                        {
                            m_playback->stop();
                            m_follow->setChecked(false);
                        }
                        m_previous->setEnabled(!pinned && m_row > 0);
                        m_next->setEnabled(!pinned && m_row + 1 < m_history->rowCount());
                        m_follow->setEnabled(!pinned);
                        m_slider->setEnabled(!pinned && m_history->rowCount());
                    });
        }
    }

    void ResultsPage::showCases()
    {
        if (!m_directory.isEmpty())
        {
            m_options->setCurrentRow(m_options->count() - 1);
        }
    }

    int ResultsPage::iteration() const
    {
        return m_history->step(m_row);
    }

    int ResultsPage::lastIteration() const
    {
        return m_history->step(m_history->rowCount() - 1);
    }

    bool ResultsPage::openDirectory(const QString &p_directory)
    {
        if (p_directory.isEmpty())
        {
            return false;
        }
        const QFileInfo supplied(p_directory);
        const auto root = supplied.isFile() && supplied.fileName().startsWith("Open MorphOpt.") ? supplied.absoluteDir()
                                                                                                : QDir(p_directory);
        if (!QFileInfo(root.filePath(restartTask)).isFile() &&
            !QFileInfo(root.filePath("MAIN_SCRIPT_FOR_RESTART.morph")).isFile() &&
            !QFileInfo(root.filePath(records)).isFile() && !QFileInfo(root.filePath("log/morphopt.log")).isFile() &&
            !QFileInfo(root.filePath("log/views")).isDir())
        {
            return false;
        }
        const auto directory = root.canonicalPath();
        if (directory.isEmpty() || !reset())
        {
            return false;
        }
        m_directory = directory;
        refresh();
        if (m_size < 0)
        {
            syncOptions();
            select(-1);
        }
        return true;
    }

    bool ResultsPage::reset()
    {
        if (m_exporting || m_pinned)
        {
            return false;
        }
        if (auto *analysis = qobject_cast<AnalysisPage *>(m_analysis))
        {
            analysis->clearResult();
        }
        m_playback->stop();
        const QSignalBlocker block(m_follow);
        m_follow->setChecked(true);
        m_directory.clear();
        m_log->refresh({});
        m_size = m_modified = -1;
        m_row = -1;
        m_selection.clear();
        m_metric = "objective";
        m_displayed = -1;
        m_viewport->clear();
        m_warning->hide();
        (void)m_history->load({});
        syncOptions();
        syncFields();
        select(-1);
        return true;
    }

    void ResultsPage::refresh()
    {
        if (m_exporting || m_directory.isEmpty())
        {
            return;
        }
        m_log->refresh(m_directory);
        const QFileInfo info(QDir(m_directory).filePath(records));
        const auto modified = info.lastModified().toMSecsSinceEpoch();
        if (m_size == info.size() && m_modified == modified)
        {
            return;
        }
        const auto previous = iteration();
        const auto count = m_history->rowCount();
        QFile csv(info.filePath());
        if ((info.exists() && !csv.open(QIODevice::ReadOnly)) ||
            !m_history->load(info.exists() ? csv.readAll() : QByteArray()))
        {
            m_warning->setText(m_chinese ? "无法读取完整的优化历史，将自动重试。"
                                         : "Cannot read a complete optimization history. Retrying automatically.");
            m_warning->show();
            return;
        }
        m_warning->hide();
        m_size = info.size();
        m_modified = modified;
        if (m_history->rowCount() <= count)
        {
            m_displayed = -1;
            // Resuming in place can reuse iteration numbers for different geometry.
            m_viewport->invalidateResultCache();
        }
        if (count && !m_history->rowCount())
        {
            m_viewport->clear();
            if (auto *analysis = qobject_cast<AnalysisPage *>(m_analysis))
            {
                analysis->clearResult();
            }
        }
        syncFields();
        syncOptions();
        select(!m_pinned && m_follow->isChecked() ? m_history->rowCount() - 1 : m_history->rowForStep(previous));
    }

    void ResultsPage::syncFields()
    {
        const QSignalBlocker block(m_curve);
        m_curve->clear();
        for (int c = 1; c < m_history->columnCount(); ++c)
        {
            if (m_history->numeric(c))
            {
                const auto label = m_history->headerData(c, Qt::Horizontal).toString();
                const auto key = m_history->key(c);
                m_curve->addItem(label, key);
                m_curve->setItemData(m_curve->count() - 1, label == key ? key : label + "\n" + key, Qt::ToolTipRole);
            }
        }
        if (m_curve->count())
        {
            m_curve->setCurrentIndex(std::max(0, m_curve->findData(m_metric)));
            m_metric = m_curve->currentData().toString();
        }
        m_curve->setEnabled(m_curve->count() > 0);
        m_curve->setToolTip(m_curve->currentData(Qt::ToolTipRole).toString());
        m_plot->setSelection(m_row, m_history->column(m_metric), m_chinese);
        auto header = m_table->horizontalHeader();
        constexpr std::array widths{96, 128, 168, 220, 280};
        for (int i = 0; i < header->count(); ++i)
        {
            const auto label = m_history->headerData(i, Qt::Horizontal).toString();
            const auto required = header->fontMetrics().horizontalAdvance(label) + 24;
            const auto it = std::lower_bound(widths.begin(), widths.end(), required);
            header->resizeSection(i, it == widths.end() ? widths.back() : *it);
        }
    }

    void ResultsPage::syncOptions()
    {
        const QSignalBlocker guard(m_options);
        m_options->clear();
        int current = 0;
        const auto add = [&](const QString &label, const QString &key)
        {
            auto item = new QListWidgetItem(label, m_options);
            item->setData(Qt::UserRole, key);
            if (key == m_selection)
            {
                current = m_options->count() - 1;
            }
        };
        add(m_chinese ? "优化指标" : "Metrics", "metrics");
        add(m_chinese ? "优化日志" : "Optimization logs", "logs");
        // Read only the multiblock index. Individual meshes are materialized when their page is selected.
        if (lastIteration() > 0)
        {
            QFile view(QDir(m_directory)
                           .filePath(QString("log/views/iteration_%1.vtm").arg(lastIteration(), 6, 10, QChar('0'))));
            if (view.open(QIODevice::ReadOnly))
            {
                QXmlStreamReader xml(&view);
                while (!xml.atEnd())
                {
                    xml.readNext();
                    if (xml.isStartElement() && xml.name() == u"Block")
                    {
                        const auto name = xml.attributes().value("name");
                        if (name == u"Part" || name == u"Material")
                        {
                            add(m_chinese ? "设计变量" : "Design variables", "design");
                            break;
                        }
                    }
                }
            }
        }
        if (!m_directory.isEmpty())
        {
            add(m_chinese ? "工况与有限元" : "Load cases and FEA", "cases");
        }
        m_options->setCurrentRow(current);
    }

    void ResultsPage::displaySelection()
    {
        const auto item = m_options->currentItem();
        if (!item)
        {
            return;
        }
        const auto key = item->data(Qt::UserRole).toString();
        const bool changed = key != m_selection;
        m_selection = key;
        if (changed)
        {
            m_playback->stop();
        }
        const auto cases = key == "cases";
        const auto design = key == "design";
        m_iterations->setVisible(cases || design);
        if (cases && m_analysis)
        {
            m_stack->setCurrentWidget(m_analysis);
        }
        else
        {
            m_stack->setCurrentIndex(design ? 2 : (key == "logs" ? 1 : 0));
        }
        if (changed && key == "logs")
        {
            m_log->refresh(m_directory);
        }
        if (!changed && m_displayed == iteration())
        {
            return;
        }
        m_displayed = iteration();
        if (cases && m_displayed > 0)
        {
            emit analysisRequested(m_directory, m_displayed);
        }
        if (design && m_displayed > 0)
        {
            m_viewport->showResult(m_directory, m_displayed);
        }
    }

    void ResultsPage::select(int p_row)
    {
        const auto count = m_history->rowCount();
        m_row = count ? std::clamp(m_pinned ? m_row : p_row, 0, count - 1) : -1;
        if (m_row + 1 >= count)
        {
            m_playback->stop();
        }
        const QSignalBlocker slider(m_slider);
        m_slider->setRange(1, std::max(count, 1));
        m_slider->setValue(m_row + 1);
        m_step->setText(QString("%1 / %2").arg(iteration()).arg(lastIteration()));
        m_export->setEnabled(count);
        m_chart->setEnabled(m_curve->count() > 0);
        m_csv->setEnabled(count);
        m_animation->setEnabled(count);
        m_files->setEnabled(count);
        m_slider->setEnabled(count && !m_pinned);
        m_previous->setEnabled(!m_pinned && m_row > 0);
        m_next->setEnabled(!m_pinned && m_row + 1 < count);
        m_plot->setSelection(m_row, m_history->column(m_metric), m_chinese);
        displaySelection();
        emit selectionChanged(m_directory, iteration());
    }

    void ResultsPage::fillArchiveMenu()
    {
        m_files->clear();
        const QDir directory(m_directory);
        const QDir source(directory.filePath(models));
        const auto step = QString::number(iteration());
        constexpr auto filters = QDir::Files | QDir::NoSymLinks;
        auto files = source.entryInfoList(
            {modelName(iteration()), "result_*_iter_" + step + ".tres", "design_gradient_" + step + ".npz"}, filters);
        const QDir view(directory.filePath(QString("log/views/iteration_%1").arg(iteration(), 6, 10, QChar('0'))));
        files.append(view.entryInfoList({"*.vti"}, filters));
        files.append(surfaceCheckpoints(m_directory, iteration()));
        if (files.isEmpty())
        {
            m_files->addAction(m_chinese ? "没有可用文件" : "No saved files")->setEnabled(false);
        }
        for (const auto &file : std::as_const(files))
        {
            const auto path = file.filePath();
            auto name = file.fileName();
            if (name.startsWith("Surface-"))
            {
                name.prepend(file.dir().dirName() + "_");
            }
            else if (file.suffix() == "vti")
            {
                name.prepend("density_");
            }
            m_files->addAction(QString(name).replace("&", "&&"), this,
                               [this, name, path]
                               {
                                   const auto target = FileDialog::getSaveFileName(this, m_files->title(),
                                                                                   QDir(m_directory).filePath(name));
                                   if (target.isEmpty() || QFileInfo(target) == QFileInfo(path))
                                   {
                                       return;
                                   }
                                   QFile file(path);
                                   QSaveFile output(target);
                                   if (file.open(QIODevice::ReadOnly) && output.open(QIODevice::WriteOnly))
                                   {
                                       while (!file.atEnd())
                                       {
                                           const auto data = file.read(1024 * 1024);
                                           if (data.isEmpty() || output.write(data) != data.size())
                                           {
                                               exportError(target);
                                               return;
                                           }
                                       }
                                       if (file.error() == QFile::NoError && output.commit())
                                       {
                                           return;
                                       }
                                   }
                                   exportError(target);
                               });
        }
    }

    void ResultsPage::exportError(const QString &p_file)
    {
        QMessageBox::warning(this, m_export->text(),
                             QString(m_chinese ? "无法导出 %1" : "Could not export %1").arg(p_file));
    }

    void ResultsPage::exportHistory()
    {
        const auto path =
            FileDialog::getSaveFileName(this, m_csv->text(), QDir(m_directory).filePath("metrics.csv"), "CSV (*.csv)");
        if (!path.isEmpty())
        {
            QSaveFile output(path);
            if (!output.open(QIODevice::WriteOnly) || !m_history->writeCsv(output) || !output.commit())
            {
                exportError(path);
            }
        }
    }

    void ResultsPage::exportChart()
    {
        QString format;
        auto path = FileDialog::getSaveFileName(this, m_chart->text(), QDir(m_directory).filePath("curve"),
                                                "PNG (*.png);;SVG (*.svg)", &format);
        if (path.isEmpty())
        {
            return;
        }
        if (QFileInfo(path).suffix().isEmpty())
        {
            path += format.startsWith("SVG") ? ".svg" : ".png";
        }
        if (!m_plot->save(path))
        {
            exportError(path);
        }
    }

    void ResultsPage::exportAnimation()
    {
        if (!iteration() || m_exporting)
        {
            return;
        }
        // Keep history and layer selection fixed while the user chooses the frame range.
        QScopedValueRollback guard(m_exporting, true);
        m_playback->stop();
        auto *analysis = m_selection == "cases" ? qobject_cast<AnalysisPage *>(m_analysis) : nullptr;
        auto *scene = analysis ? analysis->viewport() : m_viewport;
        if (analysis && analysis->busy())
        {
            QMessageBox::information(this, m_animation->text(),
                                     m_chinese ? "请先显示要导出的图层，等待加载完成。"
                                               : "Show the layers to export and wait for them to load.");
            return;
        }
        HistoryExport dialog(this, scene, m_directory, iteration(), lastIteration(), m_chinese,
                             m_selection == "design" ? scene->selectedComponentPath() : QStringList{},
                             analysis && !analysis->hasVisibleCase());
        QTemporaryDir workspace;
        if (analysis && !workspace.isValid())
        {
            QMessageBox::warning(this, m_animation->text(), workspace.errorString());
            return;
        }
        QString error;
        int displayed = iteration();
        const auto showFrame = [&](int row, QDialog *progress = nullptr)
        {
            const auto selected = m_history->step(row);
            error.clear();
            if (displayed != selected)
            {
                if (analysis)
                {
                    try
                    {
                        analysis->showAnimationFrame(selected, workspace, progress);
                    }
                    catch (const std::exception &e)
                    {
                        error = QString::fromUtf8(e.what());
                        return false;
                    }
                }
                else
                {
                    scene->showResult(m_directory, selected);
                }
                displayed = selected;
            }
            return scene->layerCount() > 0 && (!progress || progress->isVisible());
        };
        const auto restore = qScopeGuard([&] { showFrame(m_row); });
        dialog.showFrame = [&](int step)
        {
            return showFrame(m_history->rowForStep(step)) ? QString()
                   : error.isEmpty()
                       ? QString(m_chinese ? "此迭代步的预览不可用。" : "No preview available for this iteration.")
                       : error;
        };
        dialog.saveAnimation = [&](const QString &path)
        {
            const int first = m_history->rowForStep(dialog.first());
            const int count = m_history->rowForStep(dialog.last()) - first + 1;
            Animation animation(path, dialog.fps(), dialog.transparent(), &dialog);
            for (int frame = 0; frame < count; ++frame)
            {
                QCoreApplication::processEvents();
                if (!dialog.isVisible())
                {
                    return false;
                }
                if (!showFrame(first + frame, &dialog))
                {
                    throw std::runtime_error((error.isEmpty() ? path : error).toStdString());
                }
                animation.append(dialog.capture(dialog.dimensions()));
            }
            animation.finish();
            return true;
        };
        dialog.exec();
    }
}
