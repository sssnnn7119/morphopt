#include "definition_editor.h"
#include "../model/definition.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QCompleter>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStringListModel>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTimer>
#include <QVBoxLayout>

namespace morphopt::ui
{
    using namespace definition;

    namespace
    {
        QString quote(QString text)
        {
            return "'" + text.replace("\\", "\\\\").replace("'", "\\'").replace("\n", "\\n").replace("\r", "\\r") + "'";
        }

        QString callback(const QString &name, const QString &body)
        {
            const auto header = "import torch\nimport torchfea\n\n\ndef " + name +
                                "(states: dict[str, torchfea.StaticSensitivityState]) -> torch.Tensor:\n";
            return header + "    " + body.trimmed().replace("\n", "\n    ") + "\n";
        }

        class PythonColors final : public QSyntaxHighlighter
        {
        public:
            using QSyntaxHighlighter::QSyntaxHighlighter;
            void highlightBlock(const QString &text) override
            {
                const bool dark = qApp->palette().color(QPalette::Base).lightness() < 128;
                struct Rule
                {
                    QRegularExpression pattern;
                    const char *dark;
                    const char *light;
                    bool bold = false;
                };
                static const Rule rules[] = {
                    {QRegularExpression(R"(#[^\n]*)"), "#7f8997", "#597948"},
                    {QRegularExpression(R"PY("(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*')PY"), "#98c379", "#a04b2b"},
                    {QRegularExpression(
                         R"(\b(False|None|True|and|as|assert|async|await|break|class|continue|def|del|elif|else|except|finally|for|from|global|if|import|in|is|lambda|nonlocal|not|or|pass|raise|return|try|while|with|yield)\b)"),
                     "#c678dd", "#005fb8", true},
                    {QRegularExpression(R"(\b(?:self|super)\b)"), "#e5c07b", "#79539e"},
                    {QRegularExpression(R"(\b\d[\d_]*(?:\.\d+)?(?:[eE][+-]?\d+)?\b)"), "#d19a66", "#287b58"},
                    {QRegularExpression(R"(^\s*(?:@\w+|def |class ))"), "#e06c75", "#916500"}};
                for (const auto &rule : rules)
                {
                    auto matches = rule.pattern.globalMatch(text);
                    QTextCharFormat fmt;
                    fmt.setForeground(QColor(dark ? rule.dark : rule.light));
                    if (rule.bold)
                    {
                        fmt.setFontWeight(QFont::Bold);
                    }
                    while (matches.hasNext())
                    {
                        const auto match = matches.next();
                        setFormat(match.capturedStart(), match.capturedLength(), fmt);
                    }
                }
            }
        };

        class CallbackEditor final : public QPlainTextEdit
        {
        public:
            CallbackEditor(const QString &source, const QJsonObject &task, const QStringList &steps)
                : QPlainTextEdit(source)
            {
                setObjectName("pythonSource");
                setLineWrapMode(QPlainTextEdit::NoWrap);
                setMinimumHeight(140);
                setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
                setTabStopDistance(fontMetrics().horizontalAdvance(" ") * 4);
                colors = new PythonColors(document());
                suggestions = {"return ",
                               "if ",
                               "for ",
                               "import torch",
                               "len()",
                               "range()",
                               "import torchfea",
                               "states",
                               "state.apply()",
                               "state.gc",
                               "state.jacobian",
                               "assembly.gc_to_rgc(state.gc)",
                               "assembly.get_rgc_slice(",
                               "design",
                               "torchfea.StaticSensitivityState",
                               "torch.abs(",
                               "torch.cat([])",
                               "torch.clamp(",
                               "torch.flip(",
                               "torch.mean(",
                               "torch.norm(",
                               "torch.stack([])",
                               "torch.sum(",
                               "torch.where("};
                for (const auto &rp : names(task, "ReferencePoint"))
                {
                    suggestions << "assembly.get_rgc_slice(" + quote(rp) + ")";
                }
                for (const auto &load : amplitudes(task).keys())
                {
                    suggestions << "state.jacobian[" + quote(load) + "]";
                }
                for (const auto &name : steps)
                {
                    for (const auto &suffix : {"", ".gc", ".apply()", ".jacobian"})
                    {
                        suggestions << "states[" + quote(name) + "]" + suffix;
                    }
                }
                for (const QString &key : {"geometry", "materials", "feamodel"})
                {
                    suggestions << "design[" + quote(key) + "]";
                }
                completer = new QCompleter(this);
                model = new QStringListModel(this);
                completer->setWidget(this);
                completer->setModel(model);
                completer->setCaseSensitivity(Qt::CaseInsensitive);
                connect(completer, qOverload<const QString &>(&QCompleter::activated), this,
                        [this](const auto &text)
                        {
                            auto cursor = textCursor();
                            cursor.movePosition(QTextCursor::Left, QTextCursor::KeepAnchor,
                                                completer->completionPrefix().size());
                            cursor.insertText(text);
                            setTextCursor(cursor);
                        });
            }

        protected:
            void changeEvent(QEvent *event) override
            {
                QPlainTextEdit::changeEvent(event);
                if (event->type() == QEvent::PaletteChange && colors)
                {
                    colors->rehighlight();
                }
            }
            void keyPressEvent(QKeyEvent *event) override
            {
                const auto key = event->key();
                if (completer->popup()->isVisible() &&
                    (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Escape || key == Qt::Key_Tab ||
                     key == Qt::Key_Backtab))
                {
                    event->ignore();
                    return;
                }
                const bool force = key == Qt::Key_Space && event->modifiers().testFlag(Qt::ControlModifier);
                if (key == Qt::Key_Tab || key == Qt::Key_Backtab)
                {
                    const bool dedent = key == Qt::Key_Backtab || event->modifiers().testFlag(Qt::ShiftModifier);
                    auto cursor = textCursor();
                    if (!cursor.hasSelection() && !dedent)
                    {
                        cursor.insertText("    ");
                    }
                    else
                    {
                        int first = document()->findBlock(cursor.selectionStart()).blockNumber();
                        int last = document()
                                       ->findBlock(qMax(cursor.selectionStart(), cursor.selectionEnd() - 1))
                                       .blockNumber();
                        cursor.beginEditBlock();
                        for (int row = first; row <= last; ++row)
                        {
                            const auto block = document()->findBlockByNumber(row);
                            cursor.setPosition(block.position());
                            if (dedent)
                            {
                                const auto indent =
                                    QRegularExpression("^[ \\t]{0,4}").match(block.text()).capturedLength();
                                if (indent > 0)
                                {
                                    cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, indent);
                                    cursor.removeSelectedText();
                                }
                            }
                            else
                            {
                                cursor.insertText("    ");
                            }
                        }
                        cursor.endEditBlock();
                    }
                    return;
                }
                if ((key == Qt::Key_Enter || key == Qt::Key_Return) && !textCursor().hasSelection())
                {
                    const auto line = textCursor().block().text();
                    const auto spaces = QRegularExpression("^\\s*").match(line).captured();
                    insertPlainText("\n" + spaces + (line.trimmed().endsWith(':') ? "    " : ""));
                    return;
                }
                if (!force)
                {
                    QPlainTextEdit::keyPressEvent(event);
                }
                const auto cursor = textCursor();
                const auto line = cursor.block().text().left(cursor.positionInBlock());
                static const QRegularExpression prefixPattern(
                    R"((?:([a-zA-Z_]\w*(?:\.\w+|\[[^\]]+\])*)\.\s*)?([A-Za-z_]\w*|)$)");
                auto match = prefixPattern.match(line);
                const auto member = match.captured(1), prefix = match.captured(2);
                if (!force && member.isEmpty() && prefix.size() < 3)
                {
                    completer->popup()->hide();
                    return;
                }
                QStringList choices;
                for (auto item : suggestions)
                {
                    if (!member.isEmpty() && !item.startsWith(member + "."))
                    {
                        continue;
                    }
                    choices << (member.isEmpty() ? item : item.mid(member.size() + 1));
                }
                if (member.contains(QRegularExpression(R"(\.(?:gc|jacobian\[[^\]]+\])(?:\[[^\]]+\])?$)")))
                {
                    choices << QStringList{"abs()",  "backward()",  "clone()",   "cpu()", "detach()",  "device",
                                           "dtype",  "flatten()",   "item()",    "max()", "mean()",    "min()",
                                           "norm()", "numpy()",     "reshape()", "shape", "squeeze()", "sum()",
                                           "to()",   "unsqueeze()", "view()"};
                }
                model->setStringList(choices);
                completer->setCompletionPrefix(prefix);
                if (completer->completionCount() == 0)
                {
                    completer->popup()->hide();
                    return;
                }
                completer->popup()->setCurrentIndex(completer->completionModel()->index(0, 0));
                auto rect = cursorRect();
                rect.setWidth(qBound(220, completer->popup()->sizeHintForColumn(0) + 30, 650));
                completer->complete(rect);
            }

        private:
            QCompleter *completer;
            QStringListModel *model;
            PythonColors *colors = nullptr;
            QStringList suggestions;
        };
    }

    QString DefinitionEditor::initialScript() const
    {
        return callback("evaluate", "state = states[" + quote(m_order.value(0)) +
                                        "]\nassembly = state.apply()\nbegin, _ = assembly.get_rgc_slice(" +
                                        quote(names(m_document, "ReferencePoint").value(0)) +
                                        ")\nreturn assembly.gc_to_rgc(state.gc)[begin]\n");
    }

    void DefinitionEditor::scriptEditor(QVBoxLayout *layout, const QString &path)
    {
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(t("Template", "模板")));
        auto *picker = new QComboBox;
        picker->setObjectName("snippet");
        picker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        const auto options = spec("snippets", {})["items"].toArray();
        for (const QJsonValue option : options)
        {
            picker->addItem(label(option["label"]), option["key"].toString());
        }
        row->addWidget(picker, 1);
        auto *editor = new CallbackEditor(get(m_document, path + "/source").toString(), m_document, m_order);
        connect(editor, &QPlainTextEdit::textChanged, this,
                [this, editor, path] { change(path + "/source", editor->toPlainText()); });
        row->addWidget(button(t("Insert snippet", "插入片段"), [this, editor, path, options, picker]
                              { insertSnippet(path, editor, options.at(picker->currentIndex()).toObject()); }));
        layout->addLayout(row);
        auto *column = new QVBoxLayout;
        column->setSpacing(2);
        auto *caption = new QLabel(t("Inline Python script", "内嵌 Python 脚本"));
        caption->setProperty("textRole", "muted");
        column->addWidget(caption);
        column->addWidget(editor);
        layout->addLayout(column);
    }

    void DefinitionEditor::insertSnippet(const QString &path, QPlainTextEdit *editor, const QJsonObject &snippet)
    {
        QDialog dialog(this);
        dialog.setWindowTitle(t("Insert code snippet", "插入代码片段"));
        auto *layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(label(snippet["label"])));
        const bool jacobian = snippet["key"].toString().startsWith("jacobian_");
        if (jacobian)
        {
            auto *hint =
                new QLabel(t("Choose a concentrated force and moment at the same reference point. The case and six "
                             "load components will be selected automatically.",
                             "请选择同一参考点上的集中力和集中力矩。插入代码时会自动勾选工况和六个载荷分量。"));
            hint->setProperty("textRole", "warning");
            hint->setWordWrap(true);
            layout->addWidget(hint);
        }
        auto *form = new QFormLayout;
        layout->addLayout(form);
        QHash<QString, QComboBox *> fields;
        const auto parameters = snippet["params"].toArray();
        auto value = [](QComboBox *box) -> QVariant
        {
            return box->currentIndex() >= 0 && box->currentText() == box->itemText(box->currentIndex())
                       ? box->currentData()
                       : QVariant(box->currentText());
        };
        for (const QJsonValue parameter : parameters)
        {
            const auto key = parameter["key"].toString(), source = parameter["source"].toString();
            auto *combo = new QComboBox;
            combo->setObjectName(key);
            fields.insert(key, combo);
            form->addRow(label(parameter["label"]), combo);
            if (source == "load_steps")
            {
                for (const auto &name : m_order)
                {
                    combo->addItem(t("Load case ", "工况 ") + name, name);
                }
            }
            else if (source.endsWith("axis") || source == "six_component")
            {
                const int start = source == "rotation_axis" ? 3 : 0;
                const int end = source == "six_component" ? 6 : start + 3;
                for (int i = start; i < end; ++i)
                {
                    auto axis = QStringList{"X", "Y", "Z"}.at(i % 3);
                    auto title = source == "six_component" ? (i < 3 ? t("Force/displacement %1 (%2)", "力/位移 %1 (%2)")
                                                                    : t("Moment/rotation %1 (%2)", "力矩/转角 %1 (%2)"))
                                 : source == "translation_axis" ? t("Translation %1 (%2)", "平移 %1（%2）")
                                 : source == "rotation_axis"    ? t("Rotation %1 (%2)", "旋转 %1（%2）")
                                                                : t("%1 (%2)", "%1（%2）");
                    combo->addItem(title.arg(source == "rotation_axis" ? "R" + axis.toLower() : axis).arg(i), i);
                }
            }
            else
            {
                combo->setEditable(true);
                combo->addItem("", "");
                const QString family = source == "instances"          ? "instance"
                                       : source == "reference_points" ? "ReferencePoint"
                                       : source == "force_loads"      ? "ConcentratedForce"
                                       : source == "moment_loads"     ? "ConcentratedMoment"
                                                                      : "";
                if (!family.isEmpty())
                {
                    for (const auto &id : names(m_document, family))
                    {
                        combo->addItem(id + " [" + (family == "instance" ? "Instance" : family) + "]", id);
                    }
                }
                continue;
            }
            combo->setCurrentIndex(qMax(0, combo->findData(parameter["default"].toVariant())));
        }
        if (auto *element = fields.value("element_name"))
        {
            auto *instance = fields.value("instance_name");
            connect(instance, &QComboBox::currentTextChanged, &dialog,
                    [=, this]
                    {
                        auto current = value(element);
                        const QSignalBlocker block(element);
                        element->clear();
                        element->addItem("", "");
                        for (const QJsonValue part :
                             get(m_document, section(m_document, "geometry") + "/children").toArray())
                        {
                            for (const QJsonValue entry : part["children"].toArray())
                            {
                                if (entry["kind"] == "instance" && entry["name"] == value(instance).toString())
                                {
                                    for (const auto &name : partSets(part.toObject(), m_base).elements)
                                    {
                                        element->addItem(name, name);
                                    }
                                }
                            }
                        }
                        element->setCurrentIndex(qMax(0, element->findData(current)));
                    });
        }
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QJsonObject values;
        connect(buttons, &QDialogButtonBox::accepted, &dialog,
                [&]
                {
                    auto error = [&](const QString &message)
                    { QMessageBox::warning(&dialog, t("Inconsistent parameters", "参数不一致"), message); };
                    for (const QJsonValue param : parameters)
                    {
                        const auto key = param["key"].toString();
                        auto v = value(fields.value(key));
                        if (!v.isValid() || v.toString().trimmed().isEmpty())
                        {
                            error(t("Select %1.", "请选择%1。").arg(label(param["label"])));
                            return;
                        }
                        values[key] = QJsonValue::fromVariant(v);
                    }
                    if (jacobian)
                    {
                        const auto point = values.value("reference_point_name").toString();
                        const auto force = values.value("force_load_name").toString();
                        const auto moment = values.value("moment_load_name").toString();
                        if (!names(m_document, "ReferencePoint").contains(point) ||
                            !names(m_document, "ConcentratedForce").contains(force) ||
                            !names(m_document, "ConcentratedMoment").contains(moment))
                        {
                            error(t("Choose a reference point, concentrated force and concentrated moment defined in "
                                    "this model.",
                                    "雅可比模板必须选择当前模型中已定义的参考点、集中力和集中力矩。"));
                            return;
                        }
                        for (const QJsonValue load :
                             get(m_document, section(m_document, "loads") + "/children").toArray())
                        {
                            if ((load["name"] == force || load["name"] == moment) && load["params"]["rp_name"] != point)
                            {
                                error(t("The force and moment must use the selected reference point.",
                                        "集中力、集中力矩和所选参考点必须完全一致，当前选择不能插入。"));
                                return;
                            }
                        }
                    }
                    dialog.accept();
                });
        if (dialog.exec() != QDialog::Accepted)
        {
            return;
        }

        auto variable = get(m_document, path).toObject();
        const auto function = variable["function"].toString();
        const auto body = editor->toPlainText();
        auto snippetSource = snippet["body"].toString();
        for (const auto &key : values.keys())
        {
            const auto v = values.value(key);
            snippetSource.replace("{" + key + (v.isString() ? "!r}" : "}"),
                                  v.isString() ? quote(v.toString()) : QString::number(v.toInt()));
        }
        QString source;
        if ((body.trimmed().isEmpty() && QRegularExpression("^[A-Za-z_][A-Za-z0-9_]*$").match(function).hasMatch()) ||
            (function == "evaluate" && body == initialScript()))
        {
            snippetSource.replace("{states}", "states");
            source = callback(function, snippetSource + "return " + snippet["result"].toString() + "\n");
        }
        else
        {
            // Only parse the script. Never import or execute user callbacks during editing.
            static const auto parse = QString::fromLatin1(R"PY(
import ast, json, sys
body, function, row = json.loads(sys.stdin.buffer.read())
try:
    fn = next(node for node in ast.parse(body).body if isinstance(node, ast.FunctionDef) and node.name == function)
    states = (fn.args.posonlyargs + fn.args.args)[0].arg
    statements = fn.body[1:] if len(fn.body) > 1 and ast.get_docstring(fn) is not None else fn.body
    statement = next((item for item in statements if item.end_lineno >= row), statements[-1])
    decorators = getattr(statement, "decorator_list", ())
    line = decorators[0].lineno if decorators else statement.lineno
    prefix = body.splitlines()[line - 1][:statement.col_offset]
    if prefix.isspace():
        print(json.dumps([line, prefix, states]))
except (SyntaxError, ValueError, StopIteration, IndexError):
    pass
)PY");
            QProcess process;
#ifdef Q_OS_WIN
            const auto command = qEnvironmentVariable("MORPHOPT_PYTHON", "python.exe");
#else
            const auto command = qEnvironmentVariable("MORPHOPT_PYTHON", "python3");
#endif
            process.start(command, {"-I", "-S", "-c", parse});
            auto failed = [&]
            {
                QMessageBox::warning(this, t("Template", "模板"),
                                     t("Could not parse the callback with Python. Check MORPHOPT_PYTHON.",
                                       "无法调用 Python 解析回调，请检查 MORPHOPT_PYTHON。") +
                                         "\n" + process.errorString());
            };
            if (!process.waitForStarted(2000))
            {
                failed();
                return;
            }
            process.write(QJsonDocument(QJsonArray{body, function, editor->textCursor().blockNumber() + 1})
                              .toJson(QJsonDocument::Compact));
            process.closeWriteChannel();
            if (!process.waitForFinished(5000) || process.exitCode() != 0)
            {
                process.kill();
                process.waitForFinished(500);
                failed();
                return;
            }
            const auto position = QJsonDocument::fromJson(process.readAllStandardOutput()).array();
            if (position.size() != 3)
            {
                QMessageBox::warning(this, t("Template", "模板"),
                                     t("Define a valid Python callback with the load cases as its first argument and "
                                       "the body on a new line.",
                                       "请先定义有效的 Python 回调函数。第一个参数应接收工况状态，函数体请另起一行。"));
                return;
            }
            const auto prefix = position.at(1).toString();
            snippetSource.replace("{states}", position.at(2).toString());
            const int start = editor->document()->findBlockByNumber(position.at(0).toInt() - 1).position();
            source = body.left(start) + prefix + snippetSource.trimmed().replace("\n", "\n" + prefix) + "\n" +
                     body.mid(start);
        }
        auto steps = variable["steps"].toArray();
        if (!steps.contains(values.value("step_name")))
        {
            steps.append(values.value("step_name"));
        }
        variable["steps"] = steps;
        if (jacobian)
        {
            auto loads = variable["loads"].toArray();
            for (const auto &key : {"force_load_name", "moment_load_name"})
            {
                for (int i = 0; i < 3; ++i)
                {
                    const QJsonArray pair{values.value(key), i};
                    if (!loads.contains(pair))
                    {
                        loads.append(pair);
                    }
                }
            }
            variable["loads"] = loads;
        }
        variable["source"] = source;
        change(path, variable, true);
    }
}
