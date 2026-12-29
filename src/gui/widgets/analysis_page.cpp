#include "widgets/analysis_page.h"
#include "postprocess/fea_archive.h"
#include "widgets/analysis_export.h"
#include "application/kernel.h"
#include "application/definitions.h"
#include "application/editor_bindings.h"
#include <QComboBox>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QMessageBox>
#include <QPushButton>
#include <QProcess>
#include <QDialog>
#include <QCoreApplication>
#include <QScrollArea>
#include <QSplitter>
#include <QTableWidget>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTime>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace morphopt::gui
{
    namespace
    {
        QString originalLabel(const QString &name, bool chinese)
        {
            return name.isEmpty() ? (chinese ? "模型保存的载荷" : "Saved model loads")
                                  : (chinese ? "原工况 " : "Original case ") + name;
        }
    }

    AnalysisPage::AnalysisPage(QWidget *parent) : QWidget(parent)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *split = new QSplitter;
        layout->addWidget(split);
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        auto *panel = new QWidget;
        auto *col = new QVBoxLayout(panel);
        col->setContentsMargins(0, 0, 0, 0);
        auto *selection = new QWidget;
        auto *status = new QFormLayout(selection);
        m_stepLabel = new QLabel;
        m_stepLabel->setWordWrap(true);
        m_stepLabel->setTextFormat(Qt::PlainText);
        m_stepLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        m_stepLabel->setProperty("textRole", "muted");
        status->addRow(m_stepLabel);
        col->addWidget(selection);

        auto *layerWidget = new QWidget;
        auto *layers = new QVBoxLayout(layerWidget);
        layers->setContentsMargins(0, 0, 0, 0);
        m_cases = new QTreeWidget;
        m_cases->setObjectName("analysisCases");
        m_cases->setHeaderHidden(true);
        m_cases->setColumnCount(1);
        layers->addWidget(m_cases, 1);
        auto *style = new QWidget;
        auto *form = new QFormLayout(style);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        m_opacity = new QDoubleSpinBox;
        m_opacity->setObjectName("viewportOpacity");
        m_opacity->setKeyboardTracking(false);
        m_opacity->setRange(0, 1);
        m_opacity->setSingleStep(.05);
        m_opacity->setValue(1);
        m_light = new QCheckBox;
        m_contour = new QCheckBox;
        m_edges = new QCheckBox;
        m_opacityLabel = new QLabel;
        m_lightLabel = new QLabel;
        m_contourLabel = new QLabel;
        m_edgeLabel = new QLabel;
        form->addRow(m_opacityLabel, m_opacity);
        form->addRow(m_lightLabel, m_light);
        form->addRow(m_contourLabel, m_contour);
        form->addRow(m_edgeLabel, m_edges);
        layers->addWidget(style);
        col->addWidget(layerWidget, 2);
        auto *fields = new QFormLayout;
        m_fieldLabel = new QLabel;
        m_field = new QComboBox;
        m_field->setObjectName("analysisField");
        m_field->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_field->setMinimumContentsLength(12);
        m_field->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        fields->addRow(m_fieldLabel, m_field);
        m_average = new QLabel;
        m_average->setProperty("textRole", "muted");
        m_average->hide();
        fields->addRow(m_average);
        m_deformed = new QCheckBox;
        m_deformed->setObjectName("analysisDeformed");
        m_deformed->setChecked(true);
        fields->addRow(m_deformed);
        col->addLayout(fields);

        m_group = new QGroupBox;
        auto *loads = new QVBoxLayout(m_group);
        m_hint = new QLabel;
        m_hint->setWordWrap(true);
        m_hint->setProperty("textRole", "muted");
        loads->addWidget(m_hint);
        auto *buttons = new QHBoxLayout;
        m_solve = new QPushButton;
        m_solve->setObjectName("solve");
        m_solve->setProperty("actionRole", "primary");
        m_stop = new QPushButton;
        m_stop->setProperty("actionRole", "danger");
        buttons->addWidget(m_solve);
        buttons->addWidget(m_stop);
        loads->addLayout(buttons);
        m_loads = new QTableWidget(0, 2);
        m_loads->setMinimumHeight(210);
        m_loads->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_loads->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        m_loads->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        m_loads->verticalHeader()->hide();
        m_loads->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        loads->addWidget(m_loads);
        m_outputLog = new QPlainTextEdit;
        m_outputLog->setReadOnly(true);
        m_outputLog->setObjectName("analysisOutput");
        m_outputLog->setLineWrapMode(QPlainTextEdit::NoWrap);
        m_outputLog->setMaximumBlockCount(1500);
        m_export = new AnalysisExport;
        connect(m_export, &AnalysisExport::busyChanged, this,
                [this](bool active)
                {
                    if (active)
                    {
                        m_stepLabel->setText(m_chinese ? "正在导出…" : "Exporting…");
                    }
                    updateControls();
                    emit busyChanged(active);
                });
        connect(m_export, &AnalysisExport::exported, this,
                [this](const QString &path)
                {
                    m_stepLabel->setText(m_chinese ? "已导出，路径见输出" : "Exported. See output for path.");
                    m_outputLog->appendPlainText(path);
                });
        connect(m_export, &AnalysisExport::failed, this,
                [this](const QString &error)
                {
                    m_stepLabel->setText(error.isEmpty()
                                             ? (m_chinese ? "任务已停止" : "Job stopped")
                                             : (m_chinese ? "任务失败，请查看输出" : "Job failed. See output."));
                    if (!error.isEmpty())
                    {
                        m_outputLog->appendPlainText(error);
                        m_tabs->setCurrentWidget(m_outputLog);
                    }
                });
        m_tabs = new QTabWidget;
        m_tabs->addTab(m_group, "");
        m_tabs->addTab(m_export, "");
        m_tabs->addTab(m_outputLog, "");
        col->addWidget(m_tabs, 2);
        scroll->setWidget(panel);
        split->addWidget(scroll);
        m_view = new Viewport;
        split->addWidget(m_view);
        split->setStretchFactor(0, 0);
        split->setStretchFactor(1, 1);
        split->setSizes({360, 900});

        m_process = new QProcess(this);
        m_process->setProcessChannelMode(QProcess::MergedChannels);
        // Decode complete lines so a split UTF-8 character never becomes two replacement characters.
        const auto readOutput = [this](bool final)
        {
            QByteArray bytes;
            while (m_process->canReadLine())
            {
                bytes += m_process->readLine();
            }
            if (final)
            {
                bytes += m_process->readAllStandardOutput();
            }
            if (!bytes.isEmpty())
            {
                auto cursor = m_outputLog->textCursor();
                cursor.movePosition(QTextCursor::End);
                cursor.insertText(kernelText(bytes));
                m_outputLog->setTextCursor(cursor);
            }
        };
        connect(m_process, &QProcess::readyReadStandardOutput, this, [readOutput] { readOutput(false); });
        connect(m_process, &QProcess::stateChanged, this,
                [this]
                {
                    updateControls();
                    if (m_solving)
                    {
                        emit busyChanged(pinned());
                    }
                });
        connect(m_process, &QProcess::errorOccurred, this,
                [this](auto error)
                {
                    if (error == QProcess::FailedToStart)
                    {
                        if (const auto runtime = missingTorchRuntime(m_process->errorString());
                            m_solving && !runtime.isEmpty())
                        {
                            m_stepLabel->clear();
                            showTorchNotice(this, runtime, m_chinese);
                            return;
                        }
                        if (!m_solving)
                        {
                            m_view->clear();
                        }
                        m_stepLabel->setText(m_process->errorString());
                        m_outputLog->appendPlainText(m_process->errorString());
                    }
                });
        connect(m_process, &QProcess::finished, this,
                [this, readOutput](int code, QProcess::ExitStatus status)
                {
                    readOutput(true);
                    if (code || status != QProcess::NormalExit)
                    {
                        if (const auto runtime = missingTorchRuntime(m_outputLog->toPlainText(), code);
                            m_solving && !m_stopped && !runtime.isEmpty())
                        {
                            m_outputLog->clear();
                            m_stepLabel->clear();
                            updateControls();
                            showTorchNotice(this, runtime, m_chinese);
                            return;
                        }
                        m_stepLabel->setText(m_stopped
                                                 ? (m_chinese ? "任务已停止" : "Job stopped")
                                                 : (m_chinese ? "任务失败，请查看输出" : "Job failed. See output."));
                        if (!m_solving && !m_stopped)
                        {
                            m_view->clear();
                        }
                        if (!m_stopped)
                        {
                            m_tabs->setCurrentWidget(m_outputLog);
                        }
                        updateControls();
                        return;
                    }
                    if (m_solving)
                    {
                        m_outputLog->appendPlainText(m_chinese ? "有限元求解完成。" : "FEA completed.");
                        addLayer(m_layers[m_requested].name, m_directory.filePath(QString::number(m_serial)));
                        {
                            QSignalBlocker guard(m_cases);
                            for (int i = 0; i < m_layers.size(); ++i)
                            {
                                m_cases->topLevelItem(i)->setCheckState(0, i == m_layers.size() - 1 ? Qt::Checked
                                                                                                    : Qt::Unchecked);
                            }
                        }
                        m_cases->setCurrentItem(m_cases->topLevelItem(m_layers.size() - 1));
                    }
                    else
                    {
                        auto &layer = m_layers[m_requested];
                        layer.output = m_frame->filePath(QString::number(m_requested));
                        layer.view.vtpPath = layer.output + ".vtp";
                        selectLayer(m_cases->currentItem());
                    }
                });
        connect(m_cases, &QTreeWidget::currentItemChanged, this,
                [this](auto current, auto previous)
                {
                    const int index = m_cases->indexOfTopLevelItem(previous);
                    // Changing layers reloads the corresponding immutable solution. Page changes keep the edit.
                    if (index >= 0 && index < m_layers.size())
                    {
                        m_layers[index].edits.clear();
                    }
                    selectLayer(current);
                });
        connect(m_cases, &QTreeWidget::itemChanged, this,
                [this](QTreeWidgetItem *item)
                {
                    if (item->checkState(0) == Qt::Checked && m_cases->currentItem() != item)
                    {
                        m_cases->setCurrentItem(item);
                    }
                    else
                    {
                        showField();
                    }
                });
        connect(m_field, &QComboBox::currentIndexChanged, this, &AnalysisPage::showField);
        connect(m_deformed, &QCheckBox::toggled, this, &AnalysisPage::showField);
        connect(m_opacity, &QDoubleSpinBox::valueChanged, this, &AnalysisPage::updateStyle);
        for (auto *toggle : {m_light, m_contour, m_edges})
        {
            connect(toggle, &QCheckBox::toggled, this, &AnalysisPage::updateStyle);
        }
        connect(m_solve, &QPushButton::clicked, this, [this] { request(true); });
        connect(m_stop, &QPushButton::clicked, this,
                [this]
                {
                    if (!m_solving && !m_export->busy())
                    {
                        m_view->clear();
                    }
                    m_stopped = true;
                    m_export->cancel();
                    m_process->kill();
                });
        setLanguage(true);
        updateControls();
    }

    AnalysisPage::~AnalysisPage()
    {
        m_export->cancel(true);
        if (m_process->state() != QProcess::NotRunning)
        {
            m_process->disconnect(this);
            m_process->kill();
            m_process->waitForFinished();
        }
    }

    bool AnalysisPage::busy() const
    {
        return m_export->busy() || m_process->state() != QProcess::NotRunning;
    }

    bool AnalysisPage::pinned() const
    {
        return m_export->busy() || (m_solving && m_process->state() != QProcess::NotRunning);
    }

    void AnalysisPage::updateControls()
    {
        const bool idle = !busy();
        m_cases->setEnabled(idle);
        m_loads->setEnabled(idle);
        m_stop->setEnabled(!idle);

        const auto current = m_cases->indexOfTopLevelItem(m_cases->currentItem());
        const bool ready = idle && current >= 0 && !m_layers.at(current).output.isEmpty();
        for (QWidget *control : QList<QWidget *>{m_light, m_opacity, m_contour, m_edges})
        {
            control->setEnabled(ready);
        }
        if (current < 0 || m_layers.at(current).output.isEmpty())
        {
            m_field->setEnabled(false);
            m_deformed->setEnabled(false);
            m_average->hide();
            if (current < 0)
            {
                const QSignalBlocker block(m_field);
                m_field->clear();
                m_field->setToolTip({});
            }
        }
        m_export->setEnabled(ready);
        m_solve->setEnabled(ready && kernelAvailable());
    }

    void AnalysisPage::setLanguage(bool chinese)
    {
        m_chinese = chinese;
        m_export->setLanguage(chinese);
        m_view->setLanguage(chinese);
        m_opacityLabel->setText(chinese ? "透明度" : "Opacity");
        m_lightLabel->setText(chinese ? "光照" : "Lighting");
        m_contourLabel->setText(chinese ? "显示结果云图" : "Show contours");
        m_edgeLabel->setText(chinese ? "显示网格边线" : "Show mesh edges");
        m_fieldLabel->setText(chinese ? "显示分量" : "Display field");
        m_average->setText(chinese ? "节点平均" : "Nodal average");
        m_deformed->setText(chinese ? "显示变形" : "Show deformation");
        m_group->setTitle(chinese ? "载荷参数" : "Load parameters");
        m_hint->setText(chinese ? "修改当前模型副本的载荷参数，数值采用模型单位。各分量分别填写，修改后需重新求解。"
                                : "Edit the loads on a copy of the current model. Enter each component in model units, "
                                  "then solve again.");
        if (!kernelAvailable())
        {
            m_hint->setText(
                chinese
                    ? "可查看已保存的载荷和结果。修改载荷并重新求解需要 MorphOpt 优化内核。"
                    : "Saved loads and results are available. Editing loads and solving require the MorphOpt kernel.");
        }
        m_tabs->setTabText(0, m_group->title());
        m_tabs->setTabText(1, chinese ? "结果数据导出" : "Result export");
        m_tabs->setTabText(2, chinese ? "求解日志" : "Solve log");
        m_solve->setText(chinese ? "运行有限元" : "Run FEA");
        m_stop->setText(chinese ? "停止" : "Stop");
        m_loads->setHorizontalHeaderLabels(chinese ? QStringList{"载荷信息", "参数值"}
                                                   : QStringList{"Load details", "Values"});
        const QSignalBlocker labels(m_cases);
        for (int i = 0; i < m_layers.size(); ++i)
        {
            const auto &layer = m_layers[i];
            m_cases->topLevelItem(i)->setToolTip(
                0, QString(chinese ? "优化迭代：%1\n原工况：%2" : "Optimization iteration: %1\nOriginal case: %2")
                       .arg(m_step)
                       .arg(layer.name.isEmpty() ? "—" : layer.name));
            m_cases->topLevelItem(i)->setText(
                0, i < m_originals
                       ? originalLabel(layer.name, chinese)
                       : QString(chinese ? "有限元 %1 · %2" : "FEA %1 · %2").arg(i - m_originals + 1).arg(layer.time));
        }
        if (m_cases->currentItem() && !busy())
        {
            const auto current = m_cases->indexOfTopLevelItem(m_cases->currentItem());
            if (current >= 0 && !m_layers[current].output.isEmpty())
            {
                display(true);
            }
        }
    }

    void AnalysisPage::addLayer(const QString &name, const QString &output)
    {
        const QSignalBlocker blocker(m_cases);
        Layer layer;
        layer.name = name;
        layer.output = output;
        if (!output.isEmpty())
        {
            layer.time = QTime::currentTime().toString("HH:mm:ss");
            layer.log = m_outputLog->toPlainText();
            layer.view.vtpPath = output + ".vtp";
        }
        m_layers.append(layer);
        const auto label = output.isEmpty() ? originalLabel(name, m_chinese)
                                            : QString(m_chinese ? "有限元 %1 · %2" : "FEA %1 · %2")
                                                  .arg(m_layers.size() - m_originals)
                                                  .arg(layer.time);
        auto *entry = new QTreeWidgetItem(m_cases, {label});
        entry->setCheckState(0, Qt::Unchecked);
        entry->setToolTip(
            0, QString(m_chinese ? "优化迭代：%1\n原工况：%2" : "Optimization iteration: %1\nOriginal case: %2")
                   .arg(m_step)
                   .arg(name.isEmpty() ? "—" : name));
        const auto rows = std::max(3, m_cases->topLevelItemCount());
        m_cases->setMaximumHeight(std::min(240, m_cases->sizeHintForRow(0) * rows + 2 * m_cases->frameWidth()));
    }

    void AnalysisPage::clearResult()
    {
        if (pinned())
        {
            return;
        }
        if (busy())
        {
            m_stopped = true;
            m_process->kill();
            m_process->waitForFinished();
        }
        QSignalBlocker block(m_cases);
        m_cases->clear();
        m_folder.clear();
        m_layers.clear();
        m_private.clear();
        m_frame.reset();
        m_frames.clear();
        m_sources.clear();
        m_step = m_originals = 0;
        m_stepLabel->clear();
        m_loads->setRowCount(0);
        m_outputLog->clear();
        m_view->clear();
        m_export->setResult({}, 0, {});
        updateControls();
        if (m_directory.isValid())
        {
            QDir workspace(m_directory.path());
            for (auto file : workspace.entryList(QDir::Files))
            {
                workspace.remove(file);
            }
        }
    }

    bool AnalysisPage::openIteration(const QString &directory, int iteration)
    {
        if (pinned() || !m_directory.isValid())
        {
            return false;
        }
        const auto folder = directory + "/log/femodel&results";
        if (!m_folder.isEmpty() && m_folder != folder)
        {
            clearResult();
        }
        m_folder = folder;
        auto cases = fea::savedCases(folder, iteration);
        if (cases.isEmpty() && QFileInfo::exists(caseRequest({}, iteration)["model"].toString()))
        {
            cases.append(QString{}); // An unsolved model still has a mesh and editable loads.
        }
        QStringList sources;
        for (const auto &name : std::as_const(cases))
        {
            sources.append(fea::sourceStamp(caseRequest(name, iteration)));
        }
        if (m_step == iteration && !m_layers.empty() && sources == m_sources)
        {
            return true;
        }
        if (busy())
        {
            m_stopped = true;
            m_process->kill();
            m_process->waitForFinished();
        }
        QHash<QString, QPair<AnalysisModel, bool>> styles;
        QString selected;
        if (m_frame)
        {
            for (int i = 0; i < m_layers.size(); ++i)
            {
                auto &layer = m_layers[i];
                if (i < m_originals)
                {
                    auto item = m_cases->topLevelItem(i);
                    if (item == m_cases->currentItem())
                    {
                        selected = layer.name;
                    }
                    styles.insert(layer.name, {layer.view, item->checkState(0) == Qt::Checked});
                }
                else
                {
                    layer.edits.clear();
                    m_private[m_step].append(layer);
                }
            }
            qsizetype cost = 0;
            for (const auto &file : QDir(m_frame->path()).entryInfoList(QDir::Files))
            {
                cost += (file.size() + 1023) / 1024;
            }
            if (cost)
            {
                m_frames.insert(m_sources, m_frame.release(), cost);
            }
        }
        m_step = iteration;
        m_sources = sources;
        m_frame.reset(m_frames.take(m_sources));
        if (!m_frame)
        {
            m_frame = std::make_unique<QTemporaryDir>(m_directory.filePath("frame-XXXXXX"));
            if (!m_frame->isValid())
            {
                const auto error = m_frame->errorString();
                clearResult();
                m_stepLabel->setText(error);
                return false;
            }
        }
        int current = 0;
        {
            QSignalBlocker block(m_cases);
            m_cases->clear();
            m_layers.clear();
            m_loads->setRowCount(0);
            m_outputLog->clear();
            m_stepLabel->clear();
            bool visible = false;
            for (const auto &key : std::as_const(cases))
            {
                addLayer(key);
                const int i = m_layers.size() - 1;
                if (key == selected)
                {
                    current = i;
                }
                if (styles.contains(key))
                {
                    auto [view, checked] = styles.value(key);
                    view.vtpPath.clear();
                    m_layers[i].view = view;
                    if (checked)
                    {
                        m_cases->topLevelItem(i)->setCheckState(0, Qt::Checked);
                        visible = true;
                    }
                }
                // The worker commits its JSON report only after writing the mesh.
                const auto prefix = m_frame->filePath(QString::number(i));
                if (QFileInfo::exists(prefix + ".json") && QFileInfo::exists(prefix + ".vtp"))
                {
                    m_layers[i].output = prefix;
                    m_layers[i].view.vtpPath = prefix + ".vtp";
                }
            }
            m_originals = m_layers.size();
            for (const auto &entry : m_private.take(iteration))
            {
                addLayer(entry.name, entry.output);
                m_layers.last() = entry;
                m_cases->topLevelItem(m_layers.size() - 1)
                    ->setText(0, QString(m_chinese ? "有限元 %1 · %2" : "FEA %1 · %2")
                                     .arg(m_layers.size() - m_originals)
                                     .arg(entry.time));
            }
            if (!visible && !m_layers.empty())
            {
                m_cases->topLevelItem(current)->setCheckState(0, Qt::Checked);
            }
        }
        if (m_layers.empty())
        {
            m_view->clear();
            m_stepLabel->setText(m_chinese ? "该轮缺少已保存的有限元模型或工况结果。"
                                           : "No saved model and load-case result are available for this iteration.");
            updateControls();
            return false;
        }
        m_cases->setCurrentItem(m_cases->topLevelItem(current));
        return true;
    }

    void AnalysisPage::selectLayer(QTreeWidgetItem *item)
    {
        if (!item || busy())
        {
            return;
        }
        const int index = m_cases->indexOfTopLevelItem(item);
        if (index < 0)
        {
            return;
        }
        if (m_layers[index].output.isEmpty())
        {
            request(false);
            return;
        }
        // The selected case may be unchecked while other cases are visible.
        for (int i = 0; i < m_originals; ++i)
        {
            if (m_cases->topLevelItem(i)->checkState(0) == Qt::Checked && m_layers.at(i).output.isEmpty())
            {
                request(false, i);
                return;
            }
        }
        display();
    }

    QJsonObject AnalysisPage::caseRequest(const QString &name, int iteration) const
    {
        const auto step = QString::number(iteration);
        QJsonObject request{{"model", m_folder + "/femodel_" + step + ".tfea"}};
        if (!name.isEmpty())
        {
            request["case"] = name;
            request["result"] = m_folder + "/result_" + name + "_iter_" + step + ".tres";
        }
        return request;
    }

    void AnalysisPage::request(bool solve, int index)
    {
        if (busy())
        {
            return;
        }
        m_requested = index >= 0 ? index : m_cases->indexOfTopLevelItem(m_cases->currentItem());
        if (m_requested < 0)
        {
            return;
        }
        auto json = caseRequest(m_layers.at(m_requested).name, m_step);
        if (solve)
        {
            if (!kernelAvailable())
            {
                return;
            }
            QJsonObject loads;
            for (int row = 0; row < m_loads->rowCount(); ++row)
            {
                const auto load = m_loads->item(row, 0)->data(Qt::UserRole).toJsonObject();
                const auto name = load["name"].toString();
                if (!load["enabled"].toBool(true))
                {
                    continue;
                }
                QJsonArray values;
                const auto inputs = m_loads->cellWidget(row, 1)->findChildren<QLineEdit *>();
                for (auto *edit : inputs)
                {
                    bool ok;
                    double value = edit->text().toDouble(&ok);
                    if (!ok || !std::isfinite(value))
                    {
                        QMessageBox::warning(this, m_chinese ? "载荷参数无效" : "Invalid load parameters",
                                             name + (m_chinese ? " 需要有限数值。" : " requires a finite value."));
                        edit->setFocus();
                        edit->selectAll();
                        return;
                    }
                    values.append(value);
                }
                const auto type = load["type"].toString();
                if ((type == "SingleDoFJoint" || type == "SphericalJoint") && !values.empty())
                {
                    const bool stiffness = values.at(0).toDouble() <= 0;
                    const bool direction = type == "SingleDoFJoint" && values.size() > 4 &&
                                           std::all_of(values.cbegin() + 4, values.cend(),
                                                       [](QJsonValue value) { return value.toDouble() == 0; });
                    if (stiffness || direction)
                    {
                        const auto reason =
                            stiffness ? (m_chinese ? "关节刚度必须大于零。" : "Joint stiffness must be positive.")
                                      : (m_chinese ? "关节方向向量不能为零。" : "Joint direction must be nonzero.");
                        QMessageBox::warning(this, m_chinese ? "载荷参数无效" : "Invalid load parameters",
                                             name + " · " + reason);
                        auto *edit = inputs.at(stiffness ? 0 : 4);
                        edit->setFocus();
                        edit->selectAll();
                        return;
                    }
                }
                loads[name] = values;
            }
            json["loads"] = loads;
        }
        else
        {
            json["mesh_only"] = true;
        }
        m_solving = solve;
        m_stopped = false;
        if (index < 0)
        {
            m_outputLog->clear();
            m_stepLabel->setText(solve ? (m_chinese ? "有限元求解中…" : "Solving…")
                                       : (m_chinese ? "正在加载…" : "Loading…"));
        }
        const auto input = m_directory.filePath("request.json");
        const auto output =
            solve ? m_directory.filePath(QString::number(++m_serial)) : m_frame->filePath(QString::number(m_requested));
        try
        {
            writeJson(input, json);
            if (solve)
            {
                m_process->start(kernelExecutable(), {"analyze", input, output});
            }
            else
            {
                m_process->start(desktopExecutable(), {"--worker", "analyze", input, output});
            }
        }
        catch (const std::exception &error)
        {
            m_stepLabel->setText(QString::fromUtf8(error.what()));
        }
    }

    void AnalysisPage::display(bool keepLog)
    {
        const int index = m_cases->indexOfTopLevelItem(m_cases->currentItem());
        if (index < 0)
        {
            return;
        }
        auto &layer = m_layers[index];
        QFile info(layer.output + ".json");
        if (!info.open(QIODevice::ReadOnly))
        {
            m_outputLog->appendPlainText(info.errorString());
            return;
        }
        const auto data = QJsonDocument::fromJson(info.readAll()).object();
        if (!keepLog)
        {
            m_outputLog->setPlainText(layer.log);
        }
        m_stepLabel->setText(
            index < m_originals
                ? QString(m_chinese ? "已导入第 %1 轮有限元模型" : "Imported the model for iteration %1").arg(m_step)
                : QString(m_chinese ? "正在查看有限元结果 %1（优化迭代 %2）"
                                    : "Viewing FEA result %1 (optimization iteration %2)")
                      .arg(index - m_originals + 1)
                      .arg(m_step));
        {
            QSignalBlocker a(m_light), b(m_opacity), c(m_edges), d(m_contour), e(m_field);
            m_light->setChecked(layer.view.lighting);
            m_opacity->setValue(layer.view.opacity);
            m_edges->setChecked(layer.view.edges);
            m_contour->setChecked(layer.view.contour);
            const auto prior = m_field->currentData();
            m_field->clear();
            for (const auto &value : data["fields"].toArray())
            {
                const auto key = value.toString();
                auto label = key;
                if (key == "U_mag")
                {
                    label = m_chinese ? "U · 位移模长" : "U · Displacement magnitude";
                }
                else if (key == "U1" || key == "U2" || key == "U3")
                {
                    const auto axis = QString("XYZ").at(key[1].digitValue() - 1);
                    label += QString(m_chinese ? " · %1 位移" : " · %1 displacement").arg(axis);
                }
                else if (key == "S_Mises")
                {
                    label = m_chinese ? "S_Mises · 等效应力" : "S_Mises · Equivalent stress";
                }
                else if (key.startsWith('S'))
                {
                    label += m_chinese ? " · Cauchy 应力" : " · Cauchy stress";
                }
                else if (key.startsWith('E'))
                {
                    label += m_chinese ? " · Green–Lagrange 应变" : " · Green–Lagrange strain";
                }
                else if (key == "strain_energy_density")
                {
                    label = m_chinese ? "应变能密度" : "Strain energy density";
                }
                m_field->addItem(label, key);
                const auto tip =
                    key.startsWith('U')
                        ? (m_chinese ? "全局坐标系下的节点位移，采用模型单位。"
                                     : "Nodal displacement in global coordinates and model units.")
                        : (m_chinese
                               ? "全局坐标系：高斯点按参考体积加权得到单元平均值，再对相邻单元作节点平均；应变剪切分量"
                                 "为张量剪切。无此场量的节点显示为灰色。导出仍保留原始高斯点数据。"
                               : "Global axes. Integration points are weighted by reference volume, then averaged "
                                 "over adjacent elements at each node. Shear strains are tensor components. Nodes "
                                 "without data are gray. Exports retain the original integration point values.");
                m_field->setItemData(m_field->count() - 1, tip, Qt::ToolTipRole);
            }
            m_field->setCurrentIndex(std::max(0, m_field->findData(prior)));
        }
        m_loads->setRowCount(0);
        static const QMap<QString, QString> loadTypes{{"ConcentrateForce", "ConcentratedForce"},
                                                      {"Moment", "ConcentratedMoment"},
                                                      {"BodyForce", "Bodyforce"},
                                                      {"SpringRpPoint", "SpringToGround"},
                                                      {"SpringRpRp", "SpringBetweenRPs"},
                                                      {"PenaltyDof", "PenaltyDoF"}};
        const bool readOnly = !kernelAvailable();
        int parameter = 0;
        for (const QJsonValue load : data["loads"].toArray())
        {
            const int row = m_loads->rowCount();
            m_loads->insertRow(row);
            const auto type = load["type"].toString();
            const auto loadName = load["name"].toString();
            const auto target = load["target"].toString();
            auto *item = new QTableWidgetItem(loadName + "\n" + type + "\n" + target);
            item->setData(Qt::UserRole, load.toObject());
            item->setTextAlignment(Qt::AlignLeft | Qt::AlignTop);
            item->setToolTip(
                QString(m_chinese ? "载荷名称：%1\n类型：%2\n作用对象：%3" : "Load name: %1\nType: %2\nTarget: %3")
                    .arg(loadName, type, target));
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            if (!load["enabled"].toBool(true))
            {
                item->setCheckState(Qt::Unchecked);
            }
            m_loads->setItem(row, 0, item);
            auto *values = new QWidget;
            auto *column = new QVBoxLayout(values);
            column->setContentsMargins(4, 3, 4, 3);
            column->setSpacing(5);
            column->setAlignment(Qt::AlignTop);
            auto labels = definition::spec("fea_component", loadTypes.value(type, type))["amplitudes"].toArray();
            const auto numbers = load["values"].toArray();
            if (type == "Contact" || type == "ContactSelf")
            {
                // TorchFEA stores these six values in work-condition order for both contact types.
                labels = QJsonArray{QJsonArray{"Repulsion distance scale f", "罚函数距离尺度 f"},
                                    QJsonArray{"Repulsion exponent f", "罚函数指数 f"},
                                    QJsonArray{"Normal alignment transition start g", "法向对齐过渡起点 g"},
                                    QJsonArray{"Normal alignment transition end g", "法向对齐过渡终点 g"},
                                    QJsonArray{"Cutoff distance h", "罚函数阈值 h"},
                                    QJsonArray{"Relative transition width h", "距离过渡相对宽度 h"}};
            }
            else if (type == "SpringRpPoint" && numbers.size() == 4 && labels.size() == 5)
            {
                labels.removeAt(1); // The rest length is inferred from the geometry.
            }
            for (int i = 0; i < numbers.size(); ++i)
            {
                QString name = QString(m_chinese ? "载荷参数 %1" : "Load parameter %1").arg(i);
                if (i < labels.size())
                {
                    name = labels.at(i).toArray().at(m_chinese ? 1 : 0).toString();
                }
                auto *field = new QVBoxLayout;
                field->setSpacing(1);
                auto *label = new QLabel(name);
                label->setWordWrap(true);
                label->setToolTip(name);
                field->addWidget(label);
                auto number = QString::number(numbers.at(i).toDouble(), 'g', QLocale::FloatingPointShortest);
                if (!number.contains('.') && !number.contains('e'))
                {
                    number += ".0";
                }
                auto *edit = new QLineEdit(layer.edits.value(parameter, number));
                edit->setReadOnly(readOnly);
                edit->setAccessibleName(loadName + " · " + name);
                edit->setToolTip(edit->accessibleName());
                connect(edit, &QLineEdit::textEdited, this,
                        [this, index, parameter](const QString &value)
                        {
                            auto &edits = m_layers[index].edits;
                            if (edits.empty())
                            {
                                for (int row = 0; row < m_loads->rowCount(); ++row)
                                {
                                    for (auto *input : m_loads->cellWidget(row, 1)->findChildren<QLineEdit *>())
                                    {
                                        edits.append(input->text());
                                    }
                                }
                                // Edited loads invalidate fields but the saved model bundle remains available.
                                m_export->setResult(m_folder, m_step, {}, m_layers.at(index).name);
                                updateControls();
                                showField();
                            }
                            edits[parameter] = value;
                        });
                ++parameter;
                field->addWidget(edit);
                label->setBuddy(edit);
                column->addLayout(field);
            }
            m_loads->setCellWidget(row, 1, values);
        }
        m_loads->resizeRowsToContents();
        m_export->setResult(m_folder, m_step, layer.edits.isEmpty() ? layer.output : QString(), layer.name, data);
        QStringList solved;
        for (int i = m_originals; i < m_layers.size(); ++i)
        {
            solved.append(m_layers.at(i).output);
        }
        m_export->setAnalyses(solved);
        updateControls();
        showField();
    }

    void AnalysisPage::updateStyle()
    {
        const auto index = m_cases->indexOfTopLevelItem(m_cases->currentItem());
        if (index < 0)
        {
            return;
        }
        auto &model = m_layers[index].view;
        model.lighting = m_light->isChecked();
        model.opacity = m_opacity->value();
        model.contour = m_contour->isChecked();
        model.edges = m_edges->isChecked();
        showField();
    }

    void AnalysisPage::showField()
    {
        const auto index = m_cases->indexOfTopLevelItem(m_cases->currentItem());
        const bool changed = index >= 0 && !m_layers.at(index).edits.empty();
        if (changed)
        {
            m_stepLabel->setText(m_chinese ? "载荷已修改，需重新求解" : "Loads changed. Solve again.");
        }
        const auto solved = !changed && index >= 0 && (index >= m_originals || !m_layers.at(index).name.isEmpty());
        m_field->setEnabled(solved);
        m_deformed->setEnabled(solved);
        m_average->setVisible(solved && !m_field->currentData().toString().startsWith('U'));
        const auto hint = m_field->currentData(Qt::ToolTipRole).toString();
        m_field->setToolTip(hint);
        m_average->setToolTip(hint);
        showAnimationFrame(m_step, m_directory);
    }

    bool AnalysisPage::hasVisibleCase() const
    {
        for (int i = 0; i < m_originals; ++i)
        {
            if (m_cases->topLevelItem(i)->checkState(0) == Qt::Checked && !m_layers.at(i).output.isEmpty() &&
                !m_layers.at(i).name.isEmpty())
            {
                return true;
            }
        }
        return false;
    }

    void AnalysisPage::showAnimationFrame(int step, const QTemporaryDir &workspace, QDialog *progress)
    {
        QList<AnalysisModel> models;
        for (int i = 0; i < m_layers.size(); ++i)
        {
            const auto &layer = m_layers.at(i);
            if (m_cases->topLevelItem(i)->checkState(0) != Qt::Checked || layer.output.isEmpty())
            {
                continue;
            }
            if (step == m_step)
            {
                models.append(layer.view);
                continue;
            }
            // A private solve belongs only to the iteration on which it was run.
            if (i >= m_originals)
            {
                continue;
            }
            auto request = caseRequest(layer.name, step);
            request["mesh_only"] = true;
            if (!QFileInfo::exists(request.value("result").toString()))
            {
                continue;
            }
            // Reuse a single slot per visible case to bound scratch space for long runs.
            const auto input = workspace.filePath("request.json");
            const auto prefix = workspace.filePath(QString::number(i));
            writeJson(input, request);
            QProcess worker;
            worker.start(desktopExecutable(), {"--worker", "analyze", input, prefix});
            if (!worker.waitForStarted())
            {
                throw std::runtime_error(worker.errorString().toStdString());
            }
            while (worker.state() != QProcess::NotRunning)
            {
                worker.waitForFinished(progress ? 50 : -1);
                if (progress)
                {
                    QCoreApplication::processEvents();
                    if (!progress->isVisible())
                    {
                        worker.kill();
                        worker.waitForFinished();
                        return;
                    }
                }
            }
            if (worker.exitStatus() != QProcess::NormalExit || worker.exitCode() != 0)
            {
                throw std::runtime_error(kernelText(worker.readAllStandardError()).trimmed().toStdString());
            }
            auto model = layer.view;
            model.vtpPath = prefix + ".vtp";
            models.append(model);
        }
        if (models.isEmpty())
        {
            if (step != m_step)
            {
                throw std::runtime_error(
                    QString(m_chinese ? "第 %1 步没有所选工况的结果。" : "No selected case saved at step %1.")
                        .arg(step)
                        .toStdString());
            }
            m_view->clear();
        }
        else
        {
            if (!m_field->isEnabled())
            {
                for (auto &model : models)
                {
                    model.contour = false;
                }
            }
            m_view->showAnalysis(models, m_field->currentData().toString(),
                                 m_deformed->isEnabled() && m_deformed->isChecked());
        }
    }
}
