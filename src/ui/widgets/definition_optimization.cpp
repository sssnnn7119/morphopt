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
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QToolButton>
#include <QSettings>
#include <QSet>
#include <algorithm>
#include <QTableWidget>
#include <QHeaderView>
#include <QWidgetAction>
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
        select->setObjectName(steps ? "steps" : jacobian ? "jacobian_needed" : "loads");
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
        constexpr int maxWorkers = 4096;
        count->setAccessibleName(t("Worker count (1–%1)", "工作线程数（1–%1）").arg(maxWorkers));
        count->setToolTip(count->accessibleName());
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
        connect(count, &QLineEdit::textChanged, this,
                [this, count, devices](const QString &text)
                {
                    const int size = text.toInt();
                    const bool valid = size >= 1 && size <= maxWorkers;
                    devices->setEnabled(valid);
                    setInputValid(count, valid);
                });
        connect(count, &QLineEdit::editingFinished, this,
                [=, this]() mutable
                {
                    const int size = count->text().toInt();
                    if (!count->isVisible() || m_rendering || size == workers.size() || !devices->isEnabled())
                    {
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
        auto *card = new QGroupBox(name + " · " +
                                   (python ? t("Python script", "Python 脚本")
                                           : t("Reference-point displacement/rotation", "参考点位移/转角")));
        auto *layout = new QVBoxLayout(card);
        m_form->addWidget(card);
        auto *bar = new QHBoxLayout;
        bar->addStretch();
        bar->addWidget(action(t("Delete", "删除"), [this, path] { deleteCases({}, path); }, true));
        layout->addLayout(bar);
        auto *form = new QFormLayout;
        layout->addLayout(form);
        form->addRow(t("Variable name", "变量名"), nameEditor(path, "variable", name));
        if (!python)
        {
            field(form, path + "/reference_point", t("Reference point", "参考点"));
            field(form, path + "/step", t("Load case", "工况"));
            field(form, path + "/component", t("Displacement/rotation component", "位移/转角分量"));
            trackCard(card, path);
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
        trackCard(card, path);
        if (m_path == path)
        {
            QTimer::singleShot(0, card, [this, card] { m_scroll->ensureWidgetVisible(card, 8, 8); });
        }
    }

    QString DefinitionEditor::termTitle(const QString &type, bool metric) const
    {
        if (type == "workspace")
        {
            return t("Workspace objective", "工作空间目标");
        }
        if (type == "custom" || type == "custom_loss")
        {
            return metric ? t("Legacy Python metric", "旧版 Python 指标")
                          : t("Legacy Python objective", "旧版 Python 目标");
        }
        return metric ? t("Reference-point displacement/rotation metric", "参考点位移/转角指标")
                      : t("Reference-point displacement/rotation", "参考点位移/转角");
    }

    void DefinitionEditor::objective(const QString &path)
    {
        const auto data = get(m_document, path);
        const auto cases = m_order, points = names(m_document, "ReferencePoint");
        const auto target = path + "/objective_function";
        const auto variables = target + "/variables";
        const auto keys = objectiveNames(data);
        const auto sum = keys.join(" + ");
        auto *expression = new QLineEdit(data["objective_function"]["expression"].toString(sum));
        expression->setObjectName("expression");
        expression->setPlaceholderText(t("Enter an expression", "输入目标表达式"));
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(t("Expression", "目标表达式")));
        row->addWidget(expression, 1);
        auto *reset = button(t("Sum all", "全部相加"), [expression, sum] { expression->setText(sum); });
        reset->setObjectName("sumObjectives");
        reset->setEnabled(!keys.isEmpty());
        row->addWidget(reset);
        m_form->addLayout(row);

        auto *tools = new QFormLayout;
        tools->setRowWrapPolicy(QFormLayout::WrapLongRows);
        tools->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        const auto addGroup =
            [&](const QString &title, const QString &id, const QStringList &items, int columns, auto apply)
        {
            auto *label = new QLabel(title);
            label->setProperty("textRole", "sectionHeading");
            if (items.isEmpty())
            {
                auto *empty = new QLabel(t("Add an objective below", "请在下方添加目标"));
                empty->setProperty("textRole", "muted");
                tools->addRow(label, empty);
                return;
            }
            auto *grid = new QGridLayout;
            grid->setSpacing(4);
            tools->addRow(label, grid);
            columns = std::min<int>(columns, items.size());
            for (int column = 0; column < columns; ++column)
            {
                grid->setColumnStretch(column, 1);
            }
            for (int i = 0; i < items.size(); ++i)
            {
                const auto token = items.at(i);
                auto *insert = button(token,
                                      [expression, token, apply]
                                      {
                                          apply(token);
                                          expression->setFocus();
                                      });
                insert->setObjectName(id);
                insert->setFocusPolicy(Qt::TabFocus);
                grid->addWidget(insert, i / columns, i % columns);
            }
        };
        addGroup(t("Variables", "变量"), "insertObjectiveTerm", keys, 3,
                 [expression](const QString &name) { expression->insert(name); });

        const auto insertOperator = [expression](const QString &op)
        {
            const auto text = expression->text();
            const auto selected = expression->selectedText();
            const int cursor = expression->cursorPosition();
            if (op == "(" || op == ")")
            {
                if (!selected.isEmpty())
                {
                    expression->insert("(" + selected + ")");
                }
                else if (op == ")" && cursor < text.size() && text.at(cursor) == ')')
                {
                    expression->cursorForward(false);
                }
                else
                {
                    expression->insert(op);
                }
                return;
            }
            const int start = selected.isEmpty() ? cursor : expression->selectionStart();
            const auto end = start + selected.size();
            const auto left = text.left(start).trimmed();
            const bool unary = (op == "+" || op == "-") && (left.isEmpty() || QString("(+-*/^").contains(left.back()));
            const auto before = !unary && start > 0 && !text.at(start - 1).isSpace() ? " " : "";
            const auto after = !unary && (end == text.size() || !text.at(end).isSpace()) ? " " : "";
            expression->insert(before + op + after);
        };
        addGroup(t("Operators", "运算符"), "insertObjectiveOperator", {"+", "-", "*", "/", "^", "(", ")"}, 7,
                 insertOperator);

        const QStringList functions{"abs", "sqrt", "exp", "log", "sin", "cos", "tan"};
        addGroup(t("Functions", "数学函数"), "insertObjectiveFunction", functions, functions.size(),
                 [expression](const QString &name)
                 {
                     const auto selected = expression->selectedText();
                     expression->insert(name + "(" + selected + ")");
                     if (selected.isEmpty())
                     {
                         expression->cursorBackward(false);
                     }
                 });
        m_form->addLayout(tools);
        auto *hint =
            new QLabel(t("Click to insert at the cursor. Select text to add parentheses or apply a function. "
                         "Use each variable at least once. Use ^ for powers.",
                         "点击按钮在光标处插入，选中内容后可加括号或应用函数。每个变量至少使用一次，^ 表示乘方。"));
        hint->setProperty("textRole", "muted");
        hint->setWordWrap(true);
        m_form->addWidget(hint);
        connect(expression, &QLineEdit::textChanged, this,
                [this, target](const QString &text) { change(target + "/expression", text); });
        const auto append = [target, expression](QJsonObject doc, const QString &name)
        {
            const auto current = expression->text().trimmed();
            return put(doc, target + "/expression", current.isEmpty() ? name : current + " + " + name);
        };
        if (!data["objective_terms"].toArray().isEmpty())
        {
            auto *jacobian = new QFormLayout;
            m_form->addLayout(jacobian);
            chooseLoads(jacobian, path + "/jacobian_needed", false);
        }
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
            menu->setObjectName(metric ? "addMetric" : "addObjective");
            auto *hint = new QLabel(
                metric ? t("Custom metrics precede variable values in expression order. Blank names use the row index.",
                           "先记录自定义指标，再按表达式中的引用顺序记录变量值。指标名称留空时从 0 开始编号。")
                       : t("Each built-in term includes its weight and optimization direction. Python scripts return a "
                           "differentiable scalar using the selected cases and Jacobian columns.",
                           "内置目标项已包含权重和优化方向。Python 脚本可使用所选工况和雅可比列，返回一个可微标量。"));
            hint->setProperty("textRole", "muted");
            hint->setWordWrap(true);
            page->addWidget(hint);
            auto *body = new QWidget;
            body->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
            auto *cards = new QVBoxLayout(body);
            cards->setContentsMargins(4, 4, 4, 4);
            cards->setSpacing(8);
            page->addWidget(body);
            if (entries.isEmpty() && (metric || keys.isEmpty()))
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
                const auto title = termTitle(kind, metric);
                menu->addAction(title, this,
                                [=, this]
                                {
                                    auto terms = get(m_document, termPath).toArray();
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
                                    auto doc = put(m_document, termPath, terms);
                                    const auto id = QString::number(terms.size() - 1);
                                    if (!metric)
                                    {
                                        doc = append(doc, "term_" + id);
                                    }
                                    commit(doc, metric ? t("Add metric", "添加指标") : t("Add term", "添加目标项"),
                                           child(termPath, id));
                                });
            }
            for (int i = 0; i < entries.size(); ++i)
            {
                const auto term = entries.at(i);
                const auto key = child(termPath, QString::number(i));
                const bool workspaceTerm = term["type"] == "workspace";
                const auto title = termTitle(term["type"].toString(), metric);
                const auto name = term["name"].toString();
                const auto keyName = metric ? (name.isEmpty() ? QString::number(i) : name) : keys.at(i);
                auto *card = new QGroupBox(keyName + " · " + title);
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
                const bool legacy = term["type"] == "custom" || term["type"] == "custom_loss";
                if (legacy)
                {
                    auto *code = new QPlainTextEdit(term["body"].toString());
                    code->setObjectName("legacyCallback");
                    code->setReadOnly(true);
                    layout->addWidget(code);
                }
                else if (!workspaceTerm)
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
                if (!metric && !legacy)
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
            if (!metric)
            {
                menu->addAction(t("Python script", "Python 脚本"), this,
                                [=, this]
                                {
                                    int number = 0;
                                    while (keys.contains("v" + QString::number(number)))
                                    {
                                        ++number;
                                    }
                                    const auto name = "v" + QString::number(number);
                                    const auto key = child(variables, name);
                                    const auto steps = cases.isEmpty() ? QJsonArray{} : QJsonArray{cases.first()};
                                    const QJsonObject variable{{"type", "python"},
                                                               {"function", "evaluate"},
                                                               {"steps", steps},
                                                               {"loads", QJsonArray{}},
                                                               {"source", initialScript()}};
                                    commit(append(put(m_document, key, variable), name),
                                           t("Add Python script", "添加 Python 脚本"), key);
                                });
                for (const auto &name : get(m_document, variables).toObject().keys())
                {
                    editVariable(child(variables, name), name);
                }
            }
            else
            {
                auto *automatic = new QLabel;
                automatic->setObjectName("objectiveMetrics");
                automatic->setWordWrap(true);
                page->addWidget(automatic);
                const auto update = [this, automatic, keys](const QString &text)
                {
                    QStringList items;
                    for (const auto &label : objectiveMetrics(text, keys))
                    {
                        items << QString("objective_%1 = %2").arg(items.size()).arg(label);
                    }
                    automatic->setText(items.isEmpty()
                                           ? QString()
                                           : t("Automatic metrics", "自动记录的目标指标") + "\n" + items.join("\n"));
                };
                connect(expression, &QLineEdit::textChanged, automatic, update);
                update(expression->text());
            }
            cards->addStretch();
        }
    }
}
