#include "definition_editor.h"
#include "../model/definition.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include "widgets/file_dialogs.h"
#include <QFormLayout>
#include <QGridLayout>
#include <QScrollArea>
#include <QTimer>
#include <QGroupBox>
#include <QInputDialog>
#include <QLabel>
#include <QJsonDocument>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QToolButton>
#include <QSettings>
#include <QSet>
#include <algorithm>
#include <QTableWidget>
#include <QHeaderView>
#include <QWidgetAction>
#include <QRegularExpression>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace morphopt::ui
{
    using namespace definition;

    void DefinitionEditor::chooseLoads(QFormLayout *form, const QString &path, bool steps)
    {
        const auto current = get(m_document, path).toArray();
        const bool jacobian = path.endsWith("/jacobian_needed");
        auto *select = new QToolButton;
        select->setProperty("menuButton", true);
        select->setPopupMode(QToolButton::InstantPopup);
        select->setFixedHeight(30);
        select->setObjectName(steps ? "steps" : "loads");
        auto *menu = new QMenu(select);
        select->setMenu(menu);
        const auto update = [this, select, path]
        {
            QStringList labels;
            for (const QJsonValue v : get(m_document, path).toArray())
            {
                labels << (v.isString() ? v.toString() : v[0].toString() + " [" + QString::number(v[1].toInt()) + "]");
            }
            const int count = select->menu()->actions().size();
            select->setText(!count             ? t("No parameterized loads", "无可选参数载荷")
                            : labels.isEmpty() ? t("None selected", "未选择")
                                               : t("%1 / %2 selected", "已选 %1 / %2").arg(labels.size()).arg(count));
            select->setToolTip(labels.join("\n"));
        };
        auto option = [&](const QString &caption, const QJsonValue &id)
        {
            auto *item = new QCheckBox(caption);
            item->setChecked(current.contains(id));
            auto *entry = new QWidgetAction(menu);
            entry->setDefaultWidget(item);
            menu->addAction(entry);
            connect(item, &QCheckBox::toggled, this,
                    [=, this](bool checked)
                    {
                        auto next = get(m_document, path).toArray();
                        QJsonArray result;
                        for (const QJsonValue old : next)
                        {
                            if (old != id)
                            {
                                result.append(old);
                            }
                        }
                        if (checked)
                        {
                            result.append(id);
                        }
                        change(path, result);
                        update();
                    });
        };
        if (steps)
        {
            const auto cases = m_order;
            for (const auto &name : cases)
            {
                option(name, name);
            }
        }
        else
        {
            const auto loads = amplitudes(m_document);
            for (const auto &name : loads.keys())
            {
                if (jacobian)
                {
                    option(name, name);
                    continue;
                }
                const auto parameters = loads[name].toArray();
                for (int i = 0; i < parameters.size(); ++i)
                {
                    option(name + "[" + QString::number(i) + "]", QJsonArray{name, i});
                }
            }
        }
        update();
        select->setEnabled(!menu->isEmpty());
        form->addRow(jacobian ? t("Jacobian needed", "需要计算 Jacobian 的载荷")
                     : steps  ? t("Load cases", "工况")
                              : t("Jacobian columns", "雅可比矩阵列"),
                     select);
    }

    void DefinitionEditor::solver(const QString &path)
    {
        auto *form = new QFormLayout;
        auto *count = new QLineEdit;
        count->setObjectName("workerCount");
        auto workers = m_workers.split(',', Qt::SkipEmptyParts);
        if (workers.isEmpty())
        {
            workers.append(m_device);
        }
        count->setText(QString::number(workers.size()));
        form->addRow(t("Worker count", "工作线程数"), count);
        m_form->addLayout(form);
        auto title = [&](const QString &caption, const QString &description)
        {
            auto *label = new QLabel(caption);
            label->setProperty("textRole", "sectionHeading");
            m_form->addWidget(label);
            auto *note = new QLabel(description);
            note->setWordWrap(true);
            note->setProperty("textRole", "muted");
            m_form->addWidget(note);
        };
        title(t("Worker device assignments", "工作线程设备分配"),
              t("Each row represents one solver worker. Select CPU or a GPU for each worker. The table follows the "
                "worker count; new workers default to CPU.",
                "每一行对应一个求解工作线程。为每个工作线程选择 CPU 或 "
                "GPU；工作线程数改变时，分配表同步调整，新工作线程默认使用 CPU。"));
        auto *devices = new QTableWidget(workers.size(), 2);
        devices->setHorizontalHeaderLabels({t("Worker", "工作线程"), t("Compute device", "计算设备")});
        devices->setColumnWidth(1, 160);
        m_form->addWidget(devices);
        auto save = [this](const QStringList &values)
        {
            m_workers = values.join(',');
            QSettings().setValue("run/workers", m_workers);
        };
        connect(count, &QLineEdit::editingFinished, this,
                [=, this]() mutable
                {
                    const int size = count->text().toInt();
                    if (!count->isVisible() || m_rendering || size == workers.size())
                    {
                        return;
                    }
                    if (size <= 0 || size > 4096)
                    {
                        count->setText(QString::number(workers.size()));
                        return;
                    }
                    if (!m_workers.isEmpty())
                    {
                        workers = m_workers.split(',');
                    }
                    while (workers.size() < size)
                    {
                        workers.append("cpu");
                    }
                    workers.resize(size);
                    save(workers);
                    editPage();
                });
        for (int i = 0; i < workers.size(); ++i)
        {
            auto *label = new QTableWidgetItem(t("Worker ", "工作线程 ") + QString::number(i + 1));
            label->setFlags(label->flags() & ~Qt::ItemIsEditable);
            devices->setItem(i, 0, label);
            auto *device = new QComboBox;
            for (const auto &id : definition::devices())
            {
                device->addItem(id == "cpu" ? "CPU" : id);
            }
            if (m_device != "cpu" && device->findText(m_device) < 0)
            {
                device->addItem(m_device);
            }
            if (workers.at(i) != "cpu" && device->findText(workers.at(i)) < 0)
            {
                device->addItem(workers.at(i));
            }
            device->setCurrentText(workers.at(i) == "cpu" ? "CPU" : workers.at(i));
            devices->setCellWidget(i, 1, device);
            connect(device, &QComboBox::currentTextChanged, this,
                    [=, this](QString name)
                    {
                        if (name.trimmed().isEmpty())
                        {
                            return;
                        }
                        auto next = m_workers.isEmpty() ? workers : m_workers.split(',');
                        if (i >= next.size())
                        {
                            return;
                        }
                        next[i] = name.trimmed().toLower();
                        save(next);
                    });
        }
        title(t("Load-case worker groups", "工况工作线程组"),
              t("Each row is one worker group. Its cases run in the displayed order, and each case starts from the "
                "previous case result. By default, every case has its own group. Use the arrows to reorder groups and "
                "cases; add an existing case to another group to move it, or select “Separate” to create a group for "
                "that case. The pool schedules the groups.",
                "每行对应一个工作线程组；右侧列出该组依次求解的工况，下一工况使用上一工况的结果作为初值。默认每个工况单"
                "独成组。用箭头调整工作线程组和组内顺序；将已有工况添加到其他组可移动该工况，“独立成组”可将工况拆出。工"
                "作线程池负责调度各组。"));
        const auto items = path + "/task_step_list";
        auto groups = get(m_document, items).toArray();
        auto cases = m_order;
        QSet<QString> assigned;
        for (const QJsonValue group : groups)
        {
            for (const QJsonValue value : group.toArray())
            {
                assigned.insert(value.toString());
            }
        }
        for (const auto &name : cases)
        {
            if (!assigned.contains(name))
            {
                groups.append(QJsonArray{name});
            }
        }
        auto *table = new QTableWidget(groups.size(), 2);
        table->setHorizontalHeaderLabels({t("Worker group", "工作线程组"), t("Case sequence", "工况序列")});
        table->verticalHeader()->hide();
        table->setShowGrid(false);
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        m_form->addWidget(table, 1);
        for (int i = 0; i < groups.size(); ++i)
        {
            auto group = groups.at(i).toArray();
            auto *header = new QWidget;
            header->setProperty("tableGroupCell", true);
            header->setProperty("tableGroupHeader", true);
            auto *cell = new QHBoxLayout(header);
            cell->setContentsMargins(8, 8, 8, 8);
            cell->addWidget(new QLabel(t("Worker group ", "工作线程组 ") + QString::number(i + 1)));
            auto arrows = [&](QHBoxLayout *row, int j)
            {
                for (int delta : {-1, 1})
                {
                    auto *move = action(delta < 0 ? "↑" : "↓",
                                        [=, this]
                                        {
                                            auto next = groups;
                                            if (j < 0)
                                            {
                                                next.insert(i + delta, next.takeAt(i));
                                            }
                                            else
                                            {
                                                auto current = group;
                                                current.insert(j + delta, current.takeAt(j));
                                                next[i] = current;
                                            }
                                            change(items, next, true);
                                        });
                    move->setEnabled(j < 0 ? i + delta >= 0 && i + delta < groups.size()
                                           : j + delta >= 0 && j + delta < group.size());
                    row->addWidget(move);
                }
            };
            arrows(cell, -1);
            table->setCellWidget(i, 0, header);
            auto *sequence = new QWidget;
            sequence->setProperty("tableGroupCell", true);
            auto *list = new QVBoxLayout(sequence);
            list->setContentsMargins(8, 8, 8, 8);
            for (int j = 0; j < group.size(); ++j)
            {
                auto *row = new QHBoxLayout;
                row->addWidget(new QLabel(QString::number(j + 1) + ". " + group.at(j).toString()), 1);
                arrows(row, j);
                auto *split = action(t("Separate", "独立成组"),
                                     [=, this]
                                     {
                                         auto next = groups;
                                         auto current = group;
                                         next.insert(i + 1, QJsonArray{current.takeAt(j)});
                                         next[i] = current;
                                         change(items, next, true);
                                     });
                split->setEnabled(group.size() > 1);
                row->addWidget(split);
                list->addLayout(row);
            }
            auto *move = new QComboBox;
            move->addItem(t("Add or move a case…", "添加或移动工况…"));
            for (const auto &name : cases)
            {
                if (!group.contains(name))
                {
                    move->addItem(name, name);
                }
            }
            connect(move, &QComboBox::activated, this,
                    [=, this](int row)
                    {
                        if (row < 1)
                        {
                            return;
                        }
                        const auto name = move->itemData(row).toString();
                        QJsonArray next;
                        for (int id = 0; id < groups.size(); ++id)
                        {
                            auto current = groups.at(id).toArray();
                            for (int j = current.size() - 1; j >= 0; --j)
                            {
                                if (current.at(j) == name)
                                {
                                    current.removeAt(j);
                                }
                            }
                            if (id == i)
                            {
                                current.append(name);
                            }
                            if (!current.isEmpty())
                            {
                                next.append(current);
                            }
                        }
                        change(items, next, true);
                    });
            list->addWidget(move);
            table->setCellWidget(i, 1, sequence);
        }
        table->resizeRowsToContents();
    }

    void DefinitionEditor::editVariable(const QString &path, const QString &name)
    {
        const auto variable = get(m_document, path);
        const bool python = variable["type"] == "python";
        auto *card = new QGroupBox(python ? t("Python script", "Python 脚本")
                                          : t("Reference-point displacement/rotation", "参考点位移/转角"));
        auto *layout = new QVBoxLayout(card);
        m_form->addWidget(card);
        auto *bar = new QHBoxLayout;
        bar->addStretch();
        bar->addWidget(action(
            t("Delete", "删除"),
            [=, this]
            {
                auto obj = put(m_document, path, QJsonValue::Undefined);
                const auto expression = path.section('/', 0, -3) + "/expression";
                auto text = get(obj, expression).toString();
                text.remove(QRegularExpression("(?:[+-]\\s*)?\\b" + QRegularExpression::escape(name) + "\\b"));
                text = text.trimmed();
                if (text.startsWith('+'))
                {
                    text = text.mid(1).trimmed();
                }
                commit(put(obj, expression, text), t("Remove ", "移除 ") + name, m_path);
            },
            true));
        layout->addLayout(bar);
        auto *form = new QFormLayout;
        layout->addLayout(form);
        form->addRow(t("Variable name", "变量名"), nameEditor(path, "variable", name));
        if (!python)
        {
            field(form, path + "/reference_point", t("Reference point", "参考点"));
            field(form, path + "/step", t("Load case", "工况"));
            field(form, path + "/component", t("Displacement/rotation component", "位移/转角分量"));
            return;
        }
        field(form, path + "/function", t("Function name", "函数名"));
        chooseLoads(form, path + "/steps", true);
        chooseLoads(form, path + "/loads", false);
        auto *row = new QHBoxLayout;
        layout->addLayout(row);
        if (variable["file"].isString())
        {
            auto *file = new QLineEdit(QDir(m_base).absoluteFilePath(variable["file"].toString()));
            file->setReadOnly(true);
            file->setObjectName("file");
            file->setToolTip(file->text());
            row->addWidget(file, 1);
        }
        row->addWidget(button(t("Choose Python file", "选择 Python 文件"),
                              [=, this]
                              {
                                  auto file = FileDialog::getOpenFileName(this, "Python", m_base, "Python (*.py)");
                                  if (file.isEmpty())
                                  {
                                      return;
                                  }
                                  auto current = get(m_document, path).toObject();
                                  current.remove("source");
                                  current["file"] = QDir(m_base).relativeFilePath(file);
                                  change(path, current, true);
                              }));
        if (variable["file"].isString())
        {
            row->addWidget(button(t("Embed script", "内嵌脚本"),
                                  [=, this]
                                  {
                                      auto current = get(m_document, path).toObject();
                                      QFile f(QDir(m_base).absoluteFilePath(current.value("file").toString()));
                                      if (!f.open(QIODevice::ReadOnly))
                                      {
                                          QMessageBox::warning(this, "Python", f.errorString());
                                          return;
                                      }
                                      current.remove("file");
                                      current["source"] = QString::fromUtf8(f.readAll());
                                      change(path, current, true);
                                  }));
        }
        else
        {
            scriptEditor(layout, path);
        }
    }

    void DefinitionEditor::objective(const QString &path)
    {
        const auto data = get(m_document, path);
        const bool expression = data["objective_function"].isObject();
        auto *form = new QFormLayout;
        m_form->addLayout(form);
        auto *mode = new QComboBox;
        mode->addItems({t("Weighted terms", "加权目标项"),
                        t("Expression with Python or displacement variables", "表达式（Python 或位移变量）")});
        mode->setCurrentIndex(expression ? 1 : 0);
        form->addRow(t("Objective definition", "目标定义方式"), mode);
        connect(mode, &QComboBox::currentIndexChanged, this,
                [=, this](int chosen)
                {
                    if ((chosen == 1) == expression)
                    {
                        return;
                    }
                    const bool populated = expression
                                               ? (!data["objective_function"]["variables"].toObject().isEmpty() ||
                                                  !data["objective_function"]["expression"].toString().isEmpty())
                                               : (!data["objective_terms"].toArray().isEmpty() ||
                                                  !data["metrics_terms"].toArray().isEmpty() ||
                                                  !data["jacobian_needed"].toArray().isEmpty());
                    if (populated &&
                        QMessageBox::question(this, t("Objective definition", "目标定义方式"),
                                              t("Switching replaces the current objectives and metrics. Continue?",
                                                "切换将替换当前目标和指标，是否继续？")) != QMessageBox::Yes)
                    {
                        const QSignalBlocker blocker(mode);
                        mode->setCurrentIndex(expression ? 1 : 0);
                        return;
                    }
                    auto params = chosen == 1 ? node("objective", "Objective Function").value("params").toObject()
                                              : QJsonObject{{"objective_terms", QJsonArray{}},
                                                            {"metrics_terms", QJsonArray{}},
                                                            {"jacobian_needed", QJsonArray{}}};
                    change(path, params, true);
                });
        const auto cases = m_order, points = names(m_document, "ReferencePoint");
        if (expression)
        {
            auto target = path + "/objective_function";
            auto *expressionForm = new QFormLayout;
            m_form->addLayout(expressionForm);
            field(expressionForm, target + "/expression", t("Expression", "表达式"));
            auto *hint =
                new QLabel(t("Combine variables using + or −. Python functions receive the selected states and return "
                             "a differentiable scalar. Only checked Jacobian columns are computed. Unchecked columns "
                             "keep their positions and contain zeros.",
                             "使用 + 或 − 组合全部变量。Python "
                             "函数接收所选工况并返回可微标量。雅可比只计算勾选的列，保留原列号，未选列填零。"));
            hint->setProperty("textRole", "muted");
            hint->setWordWrap(true);
            m_form->addWidget(hint);
            const auto variables = target + "/variables";
            auto *actions = collection(t("Variables", "变量"));
            for (bool python : {false, true})
            {
                actions->addAction(python ? t("Python script", "Python 脚本")
                                          : t("Reference-point displacement/rotation", "参考点位移/转角"),
                                   this,
                                   [=, this]
                                   {
                                       auto function = get(m_document, target).toObject();
                                       auto entries = function.value("variables").toObject();
                                       QString name = "v1";
                                       for (int i = 2; entries.contains(name); ++i)
                                       {
                                           name = "v" + QString::number(i);
                                       }
                                       const auto step = cases.isEmpty() ? QJsonArray{} : QJsonArray{cases.first()};
                                       entries[name] = python ? QJsonObject{{"type", "python"},
                                                                            {"function", "evaluate"},
                                                                            {"steps", step},
                                                                            {"loads", QJsonArray{}},
                                                                            {"source", initialScript()}}
                                                              : QJsonObject{{"type", "displacement"},
                                                                            {"step", cases.value(0)},
                                                                            {"reference_point", points.value(0)},
                                                                            {"component", "ux"}};
                                       auto expr = function.value("expression").toString().trimmed();
                                       function["expression"] = expr.isEmpty() ? name : expr + " + " + name;
                                       function["variables"] = entries;
                                       change(target, function, true);
                                   });
            }
            auto keys = get(m_document, variables).toObject().keys();
            const auto expr = get(m_document, target + "/expression").toString();
            auto position = [&](const QString &name)
            {
                auto index = expr.indexOf(QRegularExpression("\\b" + QRegularExpression::escape(name) + "\\b"));
                return index >= 0 ? index : expr.size();
            };
            std::stable_sort(keys.begin(), keys.end(),
                             [&](const QString &a, const QString &b) { return position(a) < position(b); });
            for (const auto &name : keys)
            {
                editVariable(child(variables, name), name);
            }
            return;
        }
        auto *jacobian = new QFormLayout;
        m_form->addLayout(jacobian);
        chooseLoads(jacobian, path + "/jacobian_needed", false);
        for (bool metric : {false, true})
        {
            auto *page = m_form;
            if (metric)
            {
                auto *box = new QGroupBox(t("Optimizer metrics (optional)", "优化器指标（可选）"));
                page = new QVBoxLayout(box);
                m_form->addWidget(box);
            }
            auto *menu = collection(metric ? t("Metric items", "指标项") : t("Objective functions", "目标函数"), page);
            const auto termPath = path + (metric ? "/metrics_terms" : "/objective_terms");
            const auto entries = get(m_document, termPath).toArray();
            QString help;
            if (metric)
            {
                help = entries.isEmpty()
                           ? t("Weighted objective values are logged automatically. Additional response metrics are "
                               "recorded before them.",
                               "各项目标的加权值自动记录为指标。可另行添加响应指标，其记录顺序位于目标值之前。")
                           : t("Name each metric or leave it blank to number it from 0. Weighted terms are logged as "
                               "objective_0, objective_1, etc.",
                               "可命名各指标，留空时从 0 开始编号。加权目标项按 objective_0、objective_1 等依次记录。");
            }
            else
            {
                help = entries.isEmpty()
                           ? t("Add an objective term. Set its target and weight independently and adjust term order.",
                               "添加目标项。每项可独立设置目标值和权重，并可调整顺序。")
                           : t("Terms are evaluated in order and added after weighting. Choose a displacement target "
                               "(squared error), maximization or minimization, or add a workspace objective.",
                               "各项按顺序加权求和。位移可选择匹配目标值（平方误差）、最大化或最小化，也可添加工作空间"
                               "目标。");
            }
            auto *hint = new QLabel(help);
            hint->setProperty("textRole", "muted");
            hint->setWordWrap(true);
            page->addWidget(hint);
            auto *body = new QWidget;
            body->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
            auto *cards = new QVBoxLayout(body);
            cards->setContentsMargins(4, 4, 4, 4);
            cards->setSpacing(8);
            page->addWidget(body);
            if (entries.isEmpty())
            {
                cards->addWidget(new QLabel(metric ? t("No metrics yet.", "尚未添加指标。")
                                                   : t("No objectives yet.", "尚未添加目标函数。")));
            }
            for (const QString &kind : {"displacement", "workspace", "metric"})
            {
                if (metric != (kind == "metric"))
                {
                    continue;
                }
                const auto title = kind == "workspace" ? t("Workspace objective", "工作空间目标")
                                   : metric ? t("Reference-point displacement/rotation metric", "参考点位移/转角指标")
                                            : t("Reference-point displacement/rotation", "参考点位移/转角");
                menu->addAction(title, this,
                                [=, this]
                                {
                                    const auto target =
                                        path + (kind == "metric" ? "/metrics_terms" : "/objective_terms");
                                    auto terms = get(m_document, target).toArray();
                                    QJsonObject term{{"reference_point_name", points.value(0)},
                                                     {"type", "displacement"},
                                                     {"step_name", cases.value(0)},
                                                     {"component", "ux"}};
                                    if (kind == "workspace")
                                    {

                                        term = {{"type", "workspace"},       {"weight", 1.},
                                                {"kind", "workspace_plane"}, {"reference_point_name", points.value(0)},
                                                {"gauss_order", 2},          {"normalization", 1.},
                                                {"inputs", QJsonArray{}},    {"case_names", QJsonArray{}}};
                                    }
                                    else if (kind == "metric")
                                    {
                                        term["name"] = "";
                                    }
                                    else
                                    {
                                        term["weight"] = 1.;
                                        term["direction"] = "target";
                                        term["target"] = 0.;
                                    }
                                    terms.append(term);
                                    commit(put(m_document, target, terms), t("Add term", "添加目标项"),
                                           target + "/" + QString::number(terms.size() - 1));
                                });
            }
            for (int i = 0; i < entries.size(); ++i)
            {
                const auto term = entries.at(i);
                const auto key = child(termPath, QString::number(i));
                const bool workspaceTerm = term["type"] == "workspace";
                const auto title = workspaceTerm ? t("Workspace objective", "工作空间目标")
                                   : metric ? t("Reference-point displacement/rotation metric", "参考点位移/转角指标")
                                            : t("Reference-point displacement/rotation", "参考点位移/转角");
                const auto name = term["name"].toString();
                auto *card = new QGroupBox((metric && !name.isEmpty() ? name : QString::number(i)) + ". " + title);
                auto *layout = new QVBoxLayout(card);
                orderControls(layout, key, i, entries.size());
                if (metric)
                {
                    auto *namesForm = new QFormLayout;
                    auto *edit = new QLineEdit(name);
                    edit->setObjectName("name");
                    edit->setPlaceholderText(QString::number(i));
                    connect(edit, &QLineEdit::editingFinished, this,
                            [this, edit, key]
                            {
                                if (edit->isModified())
                                {
                                    change(key + "/name", edit->text().trimmed(), true);
                                }
                            });
                    namesForm->addRow(t("Metric name", "指标名称"), edit);
                    layout->addLayout(namesForm);
                }
                auto *row = new QFormLayout;
                layout->addLayout(row);
                if (!workspaceTerm)
                {
                    if (!metric)
                    {
                        field(row, key + "/direction", t("Optimization mode", "优化方式"), {{"default", "target"}});
                    }
                    field(row, key + "/reference_point_name", t("Reference point", "参考点"));
                    field(row, key + "/step_name", t("Load case", "工况"));
                    field(row, key + "/component", t("Displacement/rotation component", "位移/转角分量"));
                    if (!metric && term["direction"].toString("target") == "target")
                    {
                        field(row, key + "/target",
                              t("Target (model length units or rad)", "目标值（长度按模型单位，转角为 rad）"),
                              {{"default", 0.}});
                    }
                }
                if (!metric)
                {
                    field(row, key + "/weight", t("Weight", "权重"), {{"default", 1.}});
                }
                if (workspaceTerm)
                {
                    layout->addWidget(workspace(key));
                }
                trackCard(card, key);
                cards->addWidget(card);
                if (m_path == key)
                {
                    QTimer::singleShot(0, card, [this, card] { m_scroll->ensureWidgetVisible(card, 8, 8); });
                }
            }
            cards->addStretch();
        }
    }
}
