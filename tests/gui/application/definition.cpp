#include "application/definitions.h"
#include "application/editor_bindings.h"
#include "model/quickstart.h"
#include "widgets/definition_quickstart.h"
#include "widgets/definition_editor.h"

#include <algorithm>
#include <QApplication>
#include <QDir>
#include <QDialog>
#include <QComboBox>
#include <QCompleter>
#include <QKeyEvent>
#include <QSignalBlocker>
#include <QCheckBox>
#include <QPushButton>
#include <QTimer>
#include <QFile>
#include <QJsonDocument>
#include <QGroupBox>
#include <QLabel>
#include <QMenu>
#include <QLineEdit>
#include <QListWidget>
#include <QToolButton>
#include <QScrollArea>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QSettings>
#include <QTreeWidget>

#include <cstdio>
#include <stdexcept>

namespace
{
    void check(bool ok, const QString &failure)
    {
        if (!ok)
        {
            throw std::runtime_error(failure.toStdString());
        }
    }

    void checkPythonKeys(QPlainTextEdit *script)
    {
        const QSignalBlocker blocker(script);
        const auto original = script->toPlainText();
        auto *completion = script->findChild<QCompleter *>();
        check(completion, "Missing Python completion");
        const auto press = [script](Qt::Key key, Qt::KeyboardModifiers modifiers = {}, const QString &text = {})
        {
            QKeyEvent event(QEvent::KeyPress, key, modifiers, text);
            QApplication::sendEvent(script, &event);
        };

        script->setPlainText("sta");
        press(Qt::Key_End);
        check(completion->completionPrefix().isEmpty() && !completion->popup()->isVisible(),
              "Moving to the end of an identifier triggered completion");
        press(Qt::Key_T, {}, "t");
        check(completion->completionPrefix() == "stat" && completion->completionCount() > 0,
              "Typing an identifier did not offer completions");
        completion->popup()->hide();
        press(Qt::Key_Z, Qt::ControlModifier);
        check(script->toPlainText() == "sta" && !completion->popup()->isVisible() &&
                  completion->completionPrefix() == "stat",
              "Undo reopened the suggestion list");
        press(Qt::Key_Left);
        press(Qt::Key_Space, Qt::ControlModifier, " ");
        check(completion->completionPrefix() == "st" && script->toPlainText() == "sta",
              "Explicit short-prefix completion changed the document");
        completion->popup()->hide();
        script->setPlainText("state");
        script->moveCursor(QTextCursor::End);
        press(Qt::Key_Period, {}, ".");
        check(completion->completionPrefix().isEmpty() && completion->completionCount() > 0,
              "Member access did not offer completions");
        completion->popup()->hide();
        completion->activated(QString("gc"));
        check(script->toPlainText() == "state.gc", "Member insertion replaced the access expression");

        const QString lines = "one\n  two\nthree";
        script->setPlainText(lines);
        auto cursor = script->textCursor();
        cursor.setPosition(1);
        cursor.setPosition(lines.indexOf("three"), QTextCursor::KeepAnchor);
        script->setTextCursor(cursor);
        press(Qt::Key_Tab);
        const QString once = "    one\n      two\nthree";
        check(script->toPlainText() == once && script->textCursor().selectionStart() == 0 &&
                  script->textCursor().selectionEnd() == once.lastIndexOf('\n'),
              "Indent must select whole lines and exclude the trailing line at column zero");
        press(Qt::Key_Tab);
        check(script->toPlainText() == "        one\n          two\nthree", "Repeated indentation lost the selection");
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        check(script->toPlainText() == once, "Backtab did not remove one indentation level");
        press(Qt::Key_Tab, Qt::ShiftModifier);
        check(script->toPlainText() == lines, "Shift+Tab did not preserve the initial two-space indentation");
        press(Qt::Key_Z, Qt::ControlModifier);
        check(script->toPlainText() == once, "Multiline outdent must undo in a single operation");

        script->setPlainText("    if ready:");
        script->moveCursor(QTextCursor::End);
        press(Qt::Key_Return);
        check(script->toPlainText() == "    if ready:\n        ", "Missing block indentation after a colon");
        press(Qt::Key_Backtab, Qt::ShiftModifier);
        check(script->toPlainText() == "    if ready:\n    ", "Single-line outdent removed too much whitespace");
        script->setPlainText(original);
    }
}

int main(int argc, char **argv) try
{
    using namespace morphopt::gui;
    using namespace morphopt::gui::definition;
    QApplication app(argc, argv);
    QTemporaryDir config;
    check(config.isValid(), "Cannot create test settings directory");
    QCoreApplication::setOrganizationName("MorphOptTest");
    QCoreApplication::setApplicationName("Definition");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, config.path());
    check(argc == 2, "Expected example directory");
    DefinitionEditor editor;
    const QDir directory(QString::fromLocal8Bit(argv[1]));
    const auto files = directory.entryList({"*.morph"}, QDir::Files);
    check(!files.empty(), "No .morph fixtures");
    auto *tree = editor.findChild<QTreeWidget *>("modelTree");
    auto *history = editor.findChild<QListWidget *>("editHistory");
    auto *tabs = editor.findChild<QTabWidget *>();
    auto *scroll = editor.findChild<QScrollArea *>();
    check(tree && tabs && scroll && history, "Missing editor panes");
    for (const auto &name : files)
    {
        std::fprintf(stderr, "Checking %s\n", qUtf8Printable(name));
        QFile file(directory.filePath(name));
        check(file.open(QIODevice::ReadOnly), file.errorString());
        const auto document = QJsonDocument::fromJson(file.readAll()).object();
        editor.setDocument(document, directory.absolutePath());
        auto *root = tree->topLevelItem(0);
        check(root && !tree->currentItem() && root->childCount() == 3, "Controller navigation");
        const auto hints = scroll->widget()->findChildren<QLabel *>();
        check(std::ranges::any_of(hints, [](QLabel *label) {
                  return label->wordWrap() && label->property("textRole") == "muted" && !label->text().isEmpty();
              }), "The initial page must explain the model tree selection");
        check(root->child(0)->text(0).contains("[Params]") && root->child(0)->child(1)->text(0).contains("[FEAParams]"),
              "Missing parameter groups");
        auto *objective = root->child(2)->child(0);
        check(objective->text(0).contains("[ObjectiveFunction]"), "Objective under updaters");
        if (name == "03_bending_actuator_python.morph")
        {
            tree->setCurrentItem(objective);
            auto *script = scroll->widget()->findChild<QLineEdit *>("file");
            auto *loads = scroll->widget()->findChild<QToolButton *>("loads");
            auto *steps = scroll->widget()->findChild<QToolButton *>("steps");
            check(script && script->isReadOnly() && script->text().endsWith("bending_objective.py"),
                  "File-based Python variable");
            check(loads && steps && steps->text().contains("2 / 2"), "Load case and Jacobian selectors");
        }
        check(editor.issues().empty(), name + " " + editor.issues().join(", "));
        for (bool chinese : {false, true})
        {
            editor.setLanguage(chinese);
            for (QTreeWidgetItemIterator it(tree); *it; ++it)
            {
                tree->setCurrentItem(*it);
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            }
            for (int i = 0; i < tabs->count(); ++i)
            {
                tabs->setCurrentIndex(i);
            }
            tabs->setCurrentIndex(0);
        }
        check(editor.document() == document && !editor.isModified(), "Navigation changed " + name);
        if (name == "03_bending_actuator.morph")
        {
            editor.selectName("surface_0_All");
            check(tree->currentItem()->data(0, Qt::UserRole + 1) == "surface_0", "Viewport face selection");
        }
        tree->setCurrentItem(tree->topLevelItem(0));
        auto *line = scroll->widget()->findChild<QLineEdit *>("label");
        check(line, "Missing label");
        emit line->textEdited("changed");
        check(editor.document().value("label") == "changed" && editor.canUndo() && editor.isModified(),
              "Field editing");
        editor.undo();
        check(editor.document() == document && !editor.isModified() && editor.canRedo(), "Restore on undo");
        editor.redo();
        editor.markSaved();
        check(!editor.isModified() && editor.document().value("label") == "changed", "Save history");
        editor.undo();
        auto *branch = scroll->widget()->findChild<QLineEdit *>("label");
        check(branch, "Restored controller selection");
        emit branch->textEdited("alternate");
        check(history->count() == 3, "History branch was discarded");
        emit history->itemActivated(history->item(1));
        check(!editor.isModified() && editor.document().value("label") == "changed", "Restore saved branch");
        editor.undo();
        editor.redo();
        check(editor.document().value("label") == "changed", "Redo did not follow the last visited branch");

        if (name == "03_bending_actuator_python.morph")
        {
            const auto variable = section(document, "objective") + "/params/objective_function/variables/objective";
            editor.setBaseDirectory(config.path());
            editor.markSaved();
            editor.undo();
            check(editor.issues().isEmpty() && editor.document()["label"] == document["label"],
                  "Save As did not preserve history assets");
            editor.redo();
            check(!editor.isModified() && editor.issues().isEmpty(), "Rebased revision is not saved");
            editor.selectPath(section(document, "objective"));
            auto *file = scroll->widget()->findChild<QLineEdit *>("file");
            check(file && QFileInfo(file->text()).isFile(), "Rebased Python path");
            for (auto *button : scroll->widget()->findChildren<QPushButton *>())
            {
                if (button->text() == "内嵌脚本")
                {
                    button->click();
                    break;
                }
            }
            auto *script = scroll->widget()->findChild<QPlainTextEdit *>("pythonSource");
            auto *picker = scroll->widget()->findChild<QComboBox *>("snippet");
            check(script && picker && picker->count() == 12 && script->toPlainText().contains("def objective"),
                  "Python template controls");
            checkPythonKeys(script);
            const auto params = section(document, "objective") + "/params";
            auto *metrics = scroll->widget()->findChild<QMenu *>("addMetric");
            check(metrics && !metrics->actions().isEmpty(), "Missing metrics for a Python objective");
            metrics->actions().first()->trigger();
            check(get(editor.document(), params + "/metrics_terms").toArray().size() == 1 &&
                      get(editor.document(), variable + "/source").isString(),
                  "Adding a metric lost the script");
            auto *add = scroll->widget()->findChild<QMenu *>("addObjective");
            check(add && add->actions().size() == 3, "Missing objective choices");
            add->actions().first()->trigger();
            auto *expression = scroll->widget()->findChild<QLineEdit *>("expression");
            check(!scroll->widget()->findChild<QToolButton *>("jacobian_needed") &&
                      scroll->widget()->findChild<QToolButton *>("loads"),
                  "Only the Python variable should offer Jacobian selection");
            check(expression && expression->text() == "objective + term_0", "Default sum of mixed objectives");
            const auto terms = scroll->widget()->findChildren<QPushButton *>("insertObjectiveTerm");
            const auto operators = scroll->widget()->findChildren<QPushButton *>("insertObjectiveOperator");
            const auto functions = scroll->widget()->findChildren<QPushButton *>("insertObjectiveFunction");
            check(terms.size() == 2, "Expected one variable button per objective");
            const auto insert = [](const QList<QPushButton *> &buttons, const QString &token)
            {
                const auto it = std::find_if(buttons.cbegin(), buttons.cend(),
                                             [&](auto *button) { return button->text() == token; });
                check(it != buttons.cend(), "Missing expression button " + token);
                (*it)->click();
            };
            expression->selectAll();
            insert(operators, "(");
            check(expression->text() == "(objective + term_0)", "Parentheses did not wrap the selection");
            insert(operators, "*");
            insert(functions, "sqrt");
            check(expression->text() == "(objective + term_0) * sqrt()" &&
                      expression->cursorPosition() == expression->text().size() - 1,
                  "Expected the cursor inside the function");
            insert(terms, "term_0");
            insert(operators, ")");
            insert(operators, "^");
            expression->insert("2");
            expression->setSelection(1, 9);
            insert(functions, "abs");
            check(expression->text() == "(abs(objective) + term_0) * sqrt(term_0) ^ 2" && editor.issues().isEmpty(),
                  "Invalid expression built with the math buttons");
            auto *labels = scroll->widget()->findChild<QLabel *>("objectiveMetrics");
            check(labels && labels->text().contains("objective_0 = objective") &&
                      labels->text().contains("objective_2 = term_0") && !labels->text().contains("sqrt"),
                  "Automatic metrics should only list variable occurrences");
            // Function availability is checked by the selected kernel, independently of the editor's buttons.
            expression->setText("1.e-3 * term_0 + custom_fn (objective)");
            const auto saved = config.filePath("expression.morph");
            writeJson(saved, editor.document());
            check(editor.issues().isEmpty() && labels->text().contains("objective_0 = term_0") &&
                      labels->text().contains("objective_1 = objective") &&
                      get(readTask(saved).document, params + "/objective_function/expression") == expression->text(),
                  "The editor must preserve the expression and preview only variable references");
            QString formula = "sin(sin) + 1.e-3 * e + sin";
            check(objectiveMetrics(formula, {"sin", "e"}) == QStringList{"sin", "e", "sin"},
                  "Function calls and exponents are not metrics");
            expression->setText("sqrt(objective + term_0");
            check(!editor.issues().isEmpty() && labels->text().isEmpty(), "Missing parenthesis accepted");
            auto *sum = scroll->widget()->findChild<QPushButton *>("sumObjectives");
            check(sum, "Missing sum button");
            sum->click();
            check(expression->text() == objectiveNames(get(editor.document(), params)).join(" + "),
                  "Sum did not restore the default expression");
            expression->selectAll();
            insert(terms, "objective");
            insert(operators, "/");
            insert(terms, "term_0");
            expression->setSelection(expression->text().indexOf('/'), 1);
            insert(operators, "-");
            check(expression->text() == "objective - term_0", "Replacing an operator changed surrounding text");
            expression->selectAll();
            insert(operators, "-");
            insert(terms, "term_0");
            insert(operators, "+");
            insert(terms, "objective");
            check(expression->text() == "-term_0 + objective", "Unexpected spacing for unary and binary signs");
            check(labels && labels->text().contains("objective_0 = term_0") &&
                      labels->text().contains("objective_1 = objective"),
                  "Unary and binary signs changed automatic metrics");
            const auto metricLabels = labels->text();
            expression->setText("(-term_0) + objective");
            check(labels->text() == metricLabels, "Parentheses changed automatic metrics");
            const auto restored = importDocument(editor.document(), false).first;
            check(get(restored, params) == get(editor.document(), params), "Mixed objective import lost data");
            check(editor.issues().isEmpty(), "Valid mixed objective flagged");
            expression->setText("objective - term_0");
            auto *card = scroll->widget()->findChild<QGroupBox *>(params + "/objective_terms/0");
            check(card, "Missing native objective card");
            for (auto *button : card->findChildren<QToolButton *>())
            {
                if (button->text() == "删除")
                {
                    button->click();
                    break;
                }
            }
            check(get(editor.document(), params + "/objective_function/expression") == "objective - ?" &&
                      !editor.issues().isEmpty(),
                  "Removing an operand silently changed a custom difference");
            editor.undo();
            editor.setDocument(put(editor.document(), params + "/metrics_terms/0/name", "objective_1"),
                               directory.absolutePath());
            check(!editor.issues().isEmpty(), "Duplicate automatic metric name accepted");
            auto invalid = put(document, variable + "/loads", QJsonArray{QJsonValue(QJsonArray{"pressure_1", 1})});
            editor.setDocument(invalid, directory.absolutePath());
            check(!editor.diagnostics().isEmpty() && editor.diagnostics().first().first == variable,
                  "Invalid Jacobian column must identify its Python variable");
        }
        if (name == "03_bending_actuator.morph")
        {
            const auto updater = section(document, "updater") + "/params/geometry/0";
            const auto cavity = section(document, "geometry") + "/children/0/children/2";
            editor.setDocument(put(document, cavity + "/params/length", 7.), directory.absolutePath());
            check(!editor.issues().isEmpty() && editor.diagnostics().first().first == cavity,
                  "A short cylinder with free ends must be reported at the surface");
            editor.setDocument(put(document, cavity + "/params/length", 8.), directory.absolutePath());
            check(editor.issues().isEmpty(), "Two hemispheres may share an equator");
            const auto invalid = put(document, updater + "/update_strategy/params/weight_change_limit", 1);
            editor.setDocument(invalid, directory.absolutePath());
            check(!editor.issues().isEmpty() && editor.diagnostics().first().first == updater,
                  "Invalid adaptive strategy");
        }
        if (name == "05_gripper.morph")
        {
            const auto materials = section(document, "materials");
            const auto body = materials + "/children/0";
            const auto volume = section(document, "updater") + "/params/materials/0/constraints/2/params/elementname";
            const auto geometry = section(document, "geometry") + "/children";
            auto sample = put(document, volume, "");
            auto tube = node("part", "tube", "OffsetBoundaryPart");
            auto outer = node("surface", "outer", "cpgeo_cylinder");
            outer = put(put(outer, "/params/r0", 15.), "/params/length", 80.);
            tube["children"] = QJsonArray{outer};
            sample = put(sample, geometry, QJsonArray{get(document, geometry + "/0"), tube});
            auto shell = node("material", "shell", "HomogeneousMaterial");
            shell = put(shell, "/params/part_name", "tube");
            sample = put(sample, materials + "/children", QJsonArray{get(document, body), shell});
            editor.setDocument(sample, directory.absolutePath());
            check(get(editor.document(), volume) == "C3D4", "Empty VolFrac must inherit the SIMP block");
            editor.selectPath(materials);
            auto *card = scroll->widget()->findChild<QGroupBox *>(body);
            check(card && scroll->widget()->findChild<QGroupBox *>(materials + "/children/1"),
                  "The material page must display both cards");
            auto *initial = card->findChild<QComboBox *>("initial_field");
            check(initial && initial->currentIndex() == 0 && !card->findChild<QLineEdit *>("file"),
                  "SIMP defaults to a uniform field");
            initial->setCurrentIndex(1);
            card = scroll->widget()->findChild<QGroupBox *>(body);
            const auto loaded = get(editor.document(), body + "/params").toObject();
            check(loaded.contains("file") && !loaded.contains("bounding_box") && !loaded.contains("degree") &&
                      !loaded.contains("initial_ratio") && !loaded.contains("simp_field_resolution") &&
                      card->findChild<QLineEdit *>("file") && !editor.issues().empty(),
                  "File initialization must require a field and hide its archived grid parameters");
            QTemporaryFile badField(QDir::tempPath() + "/bad-field-XXXXXX.npz");
            check(badField.open(), "Creating invalid field fixture");
            badField.write("invalid");
            badField.close();
            auto *field = card->findChild<QLineEdit *>("file");
            field->setText(badField.fileName());
            field->editingFinished();
            check(std::ranges::any_of(editor.diagnostics(), [&](const auto &issue) { return issue.first == body; }),
                  "An invalid SIMP archive must be reported at its material");
            card->findChild<QComboBox *>("initial_field")->setCurrentIndex(0);
            card = scroll->widget()->findChild<QGroupBox *>(body);
            check(!get(editor.document(), body + "/params").toObject().contains("file") &&
                      get(editor.document(), body + "/params/initial_ratio").isDouble(),
                  "Returning to a uniform field must restore the grid editor");
            auto *part = card->findChild<QComboBox *>("part_name");
            check(part && part->findData("tube") >= 0, "Missing SIMP part choice");
            part->setCurrentIndex(part->findData("tube"));
            check(get(editor.document(), body + "/params/bounding_box").toArray() ==
                      QJsonArray{-15, 15, -15, 15, 0, 80},
                  "SIMP bounds must follow the outer cylinder");
            check(get(editor.document(), volume) == "" && editor.issues().join(" ").contains("SIMP"),
                  "A mixed mesh requires an explicit element block");
            editor.selectPath(body);
            card = scroll->widget()->findChild<QGroupBox *>(body);
            auto *block = card->findChild<QComboBox *>("elementname");
            check(block && block->findData("C3D6") >= 0, "Missing wedge block");
            block->setCurrentIndex(block->findData("C3D6"));
            check(get(editor.document(), volume) == "C3D6", "VolFrac must follow the selected block");
            editor.undo();
            check(get(editor.document(), volume) == "", "Undo must restore the previous block");
        }
        if (name == "04_workspace3T.morph")
        {
            const auto term = section(document, "objective") + "/params/objective_terms/0";
            editor.selectPath(section(document, "objective"));
            auto *gauss = scroll->widget()->findChild<QSpinBox *>("gauss_order");
            check(gauss, "Missing workspace controls");
            gauss->setValue(3);
            check(editor.orderedSteps().size() == 54, "Workspace order did not regenerate");
            editor.undo();
            check(editor.orderedSteps().size() == 24, "Workspace order undo");
            const auto generateCases = [](const QJsonObject &document, const QString &term)
            {
                auto task = fromQt(document);
                morphopt::model::workspace_cases(task, morphopt::model::Path(term.toStdString()));
                return toQt(task);
            };
            auto generated = generateCases(document, term);
            const auto expected = get(document, section(document, "steps") + "/params/step_values").toObject();
            const auto actual = get(generated, section(document, "steps") + "/params/step_values").toObject();
            check(expected.size() == 24 && actual.keys() == expected.keys(), "Unexpected workspace cases");
            for (const auto &id : expected.keys())
            {
                for (const auto &load : expected[id].toObject().keys())
                {
                    check(qAbs(expected[id][load][0].toDouble() - actual[id][load][0].toDouble()) < 1e-12,
                          "Incorrect Gauss amplitude");
                }
            }

            // Reduce the quadrature order. Retain shared cases both inside and outside
            // the new index range, and preserve the defaults of unsampled joint parameters.
            const auto ids = get(generated, term + "/case_names").toArray();
            const auto objective = section(generated, "objective") + "/params";
            const auto solver = section(generated, "solver") + "/params/task_step_list";
            const auto loads = section(generated, "loads") + "/children";
            const auto steps = section(generated, "steps") + "/params";
            auto components = get(generated, loads).toArray();
            components.append(node("fea_component", "joint", "SingleDoFJoint"));
            auto shared = put(generated, loads, components);
            // Older Clang versions copy the inner array for QJsonArray{QJsonArray{...}}.
            shared = put(shared, solver, QJsonArray{QJsonValue(QJsonArray{ids.last()})});
            shared = put(shared, objective + "/metrics_terms", QJsonArray{QJsonObject{{"step_name", ids.first()}}});
            shared = put(shared, objective + "/objective_function/variables/python/steps", QJsonArray{ids.at(1)});
            shared = put(shared, objective + "/objective_function/variables/position/step", ids.at(2));
            const auto callback = objective + "/objective_function/variables/inline";
            const auto script = QString::fromUtf8(R"PY(def evaluate(states):
    # states['%1'] and states['%2'] are examples
    label = "longer %1"
    return ("📐", states['%1'].gc, states["%1"].gc)
)PY")
                                    .arg(ids.at(4).toString(), ids.at(5).toString());
            shared =
                put(shared, callback, QJsonObject{{"type", "python"}, {"function", "evaluate"}, {"source", script}});
            const auto renamed = rename(shared, "case", ids.at(4).toString(), "工况 \"B\"");
            const auto expectedScript = QString::fromUtf8(R"PY(def evaluate(states):
    # states['%1'] and states['%2'] are examples
    label = "longer %1"
    return ("📐", states["工况 \"B\""].gc, states["工况 \"B\""].gc)
)PY")
                                            .arg(ids.at(4).toString(), ids.at(5).toString());
            check(get(renamed, callback + "/source") == expectedScript,
                  "Rename only exact case literals, preserving comments, Unicode and longer strings");
            const auto again = rename(renamed, "case", "工况 \"B\"", "final");
            check(get(again, callback + "/source").toString().count("states[\"final\"]") == 2,
                  "An escaped case name must still be recognized on the next rename");
            auto terms = get(shared, objective + "/objective_terms").toArray();
            terms.append(QJsonObject{{"type", "displacement"}, {"step_name", ids.at(3)}});
            shared = put(shared, objective + "/objective_terms", terms);
            const auto sampled = generateCases(put(shared, term + "/gauss_order", 1), term);
            const auto samples = get(sampled, term + "/case_names").toArray();
            const auto values = get(sampled, steps + "/step_values").toObject();
            const auto owners = get(sampled, steps + "/generated_by").toObject();
            check(samples.size() == 6 && owners.size() == 6, "Resampling must create six workspace-owned cases");
            check(values.size() == 12,
                  QString("Resampling must retain six shared cases and create six samples; found %1 cases")
                      .arg(values.size()));
            for (int i : {0, 1, 2, 3, 4, 23})
            {
                const auto id = ids.at(i).toString();
                check(!owners.contains(id) && !samples.contains(id) && values.value(id) == actual.value(id),
                      "A shared case was overwritten or left under workspace ownership");
            }
            for (const QJsonValue id : samples)
            {
                check(values.value(id.toString())["joint"] == QJsonArray{1, 0, 0, 0, 0, 0, 0, 0, 0, 1},
                      "Resampling must preserve the default joint stiffness and direction");
            }
            auto references = get(generated, loads).toArray();
            references.append(node("fea_component", "RP_other", "ReferencePoint"));
            auto edited = put(generated, loads, references);
            edited = put(edited, child(steps + "/step_values", ids.first().toString()) + "/pressure_1/0", .123);
            const auto changeReference = [&](const QJsonObject &model)
            {
                editor.setDocument(model, directory.absolutePath());
                editor.selectPath(term);
                auto *point = scroll->widget()->findChild<QComboBox *>("reference_point_name");
                check(point && point->findData("RP_other") >= 0, "Missing second workspace reference point");
                point->setCurrentIndex(point->findData("RP_other"));
                check(get(editor.document(), term + "/reference_point_name") == "RP_other",
                      "Reference point was not committed");
            };
            changeReference(edited);
            check(editor.issues().isEmpty() && get(editor.document(), steps) == get(edited, steps),
                  "Changing the measured point must preserve edited samples");

            auto *upper = scroll->widget()->findChild<QLineEdit *>("upper");
            check(upper, "Missing workspace upper limit");
            const auto original = upper->text();
            upper->setText("0");
            emit upper->textEdited("0");
            check(!editor.issues().isEmpty() && tree->currentItem()->data(0, Qt::UserRole + 2).toBool(),
                  "An invalid upper limit must block launch before leaving the field");
            upper->setText(original);
            emit upper->textEdited(original);
            check(editor.issues().isEmpty(), "Correcting an upper limit did not clear its warning");
            auto *input = upper->parentWidget()->findChild<QCheckBox *>();
            check(input && input->isChecked(), "Missing selected workspace input");
            input->setChecked(false);
            auto *status = scroll->widget()->findChild<QLabel *>("workspaceStatus");
            check(status && !editor.issues().isEmpty() && editor.diagnostics().first().first == term &&
                      tree->currentItem()->toolTip(0).contains(status->text()),
                  "Incomplete inputs must give the same warning on the workspace and model tree");
            editor.undo();
            check(editor.issues().isEmpty(), "Undo must clear the incomplete workspace warning");

            auto cleared = put(edited, term + "/case_names", QJsonArray{});
            changeReference(cleared);
            check(!editor.issues().isEmpty() && get(editor.document(), term + "/case_names").toArray().isEmpty(),
                  "Changing the measured point must respect cleared case references");
            auto fresh = put(cleared, term + "/id", QJsonValue::Undefined);
            fresh = put(fresh, term + "/reference_point_name", "");
            fresh = put(fresh, steps + "/step_values", QJsonObject{});
            fresh = put(fresh, steps + "/generated_by", QJsonObject{});
            changeReference(fresh);
            check(editor.issues().isEmpty() && editor.orderedSteps().size() == 24,
                  "Selecting the first reference point should complete a new workspace");

            const auto duplicate = put(generated, term + "/inputs/1/parameters/0", QJsonArray{"pressure_1", 0});
            const auto wrongOrder = put(generated, term + "/gauss_order", 1);
            const auto missing = put(generated, term + "/case_names/0", "missing");
            for (const auto &invalid : {duplicate, wrongOrder, missing})
            {
                editor.setDocument(invalid, directory.absolutePath());
                check(!editor.issues().isEmpty() && editor.diagnostics().first().first == term,
                      "Invalid workspace parameters and case links must be reported at their objective");
            }
        }
    }
    QTemporaryFile mesh;
    check(mesh.open(), "Cannot open temporary mesh");
    mesh.write("*Part, name=Base\n*Nset, nset=fix\n*End Part\n*Part, Name=Lid\n*Surface, TYPE=ELEMENT, "
               "name=outer\n*End Part\n");
    mesh.close();
    const auto catalog = inpParts(mesh.fileName());
    check(catalog.size() == 2 && catalog[0].nodes == QStringList{"fix"} && catalog[1].name == "Lid" &&
              catalog[1].surfaces == QStringList{"outer"},
          "INP sets");
    const auto empty = DefinitionEditor::blankDocument("sample");
    {
        const auto geometry = section(empty, "geometry") + "/children";
        const auto loads = section(empty, "loads") + "/children";
        auto fixed = put(node("fea_component", "fixed", "BoundaryCondition"), "/params/instance_name", "base-1");
        fixed = put(fixed, "/params/set_nodes_name", "nodes_xmin");
        auto point = put(node("fea_component", "point", "BoundaryConditionRP"), "/params/rp_name", "origin");
        auto joint = put(node("fea_component", "joint", "SphericalJoint"), "/params/rp_name1", "origin");
        joint = put(joint, "/params/rp_name2", "origin");
        auto model = put(empty, geometry, QJsonArray{node("part", "base", "BoxPart")});
        model = put(model, loads,
                    QJsonArray{fixed, point, joint, node("fea_component", "origin", "ReferencePoint"),
                               node("fea_component", "end", "ReferencePoint"),
                               node("fea_component", "lock", "PenaltyDoF")});
        editor.setDocument(model, directory.absolutePath());
        const auto selectedHasIssue = [&] { return tree->currentItem()->data(0, Qt::UserRole + 2).toBool(); };
        editor.selectPath(loads + "/0");
        auto *card = scroll->widget()->findChild<QGroupBox *>(loads + "/0");
        check(card && !selectedHasIssue(), "Valid displacement boundary");
        const auto axes = card->findChildren<QCheckBox *>();
        check(axes.size() == 3 && !axes.first()->accessibleName().isEmpty(), "Node sets only have three translations");
        for (auto *box : axes)
        {
            box->setChecked(false);
        }
        check(selectedHasIssue(), "An empty boundary condition needs a selection");
        axes.last()->setChecked(true);
        check(!selectedHasIssue() && get(editor.document(), loads + "/0/params/index_dof") == QJsonArray{2},
              "Fixing one translation clears the boundary issue");
        editor.selectPath(loads + "/1");
        card = scroll->widget()->findChild<QGroupBox *>(loads + "/1");
        check(card && card->findChildren<QCheckBox *>().size() == 6, "Reference points also have rotations");
        editor.selectPath(loads + "/2");
        card = scroll->widget()->findChild<QGroupBox *>(loads + "/2");
        auto *endpoint = card ? card->findChild<QComboBox *>("rp_name2") : nullptr;
        check(endpoint && !endpoint->isEditable() && selectedHasIssue(), "Joint needs two different points");
        endpoint->setCurrentIndex(endpoint->findData("end"));
        check(!selectedHasIssue(), "Selecting a distinct endpoint clears the joint issue");
        editor.selectPath(loads + "/5");
        check(selectedHasIssue(), "Penalty needs a target");
        card = scroll->widget()->findChild<QGroupBox *>(loads + "/5");
        auto *target = card ? card->findChild<QComboBox *>("obj_name") : nullptr;
        check(target && target->findData("origin") >= 0, "Missing reference point in penalty targets");
        target->setCurrentIndex(target->findData("origin"));
        check(!selectedHasIssue(), "Selected reference point should accept a translational penalty");

        auto cad = node("part", "solid", "CADPart");
        auto box = node("cad_operation", "base", "Box");
        auto shift = put(node("cad_operation", "shift", "Translate"), "/params/input_id", "base");
        auto reuse = put(node("cad_operation", "reuse", "Translate"), "/params/input_id", "base");
        cad["children"] = QJsonArray{node("instance", "solid-1"), box, shift, reuse};
        editor.setDocument(put(empty, geometry, QJsonArray{cad}), directory.absolutePath());
        editor.selectPath(geometry + "/0/children/2");
        check(!selectedHasIssue(), "First transform consumes its input");
        editor.selectPath(geometry + "/0/children/3");
        check(selectedHasIssue(), "A consumed CAD feature cannot be reused");

        const auto materials = section(empty, "materials") + "/children";
        const auto params = materials + "/0/params";
        auto material = put(node("material", "rubber", "HomogeneousMaterial"), "/params/part_name", "base");
        editor.setDocument(put(model, materials, QJsonArray{material}), directory.absolutePath());
        editor.selectPath(materials + "/0");
        auto *law = scroll->widget()->findChild<QComboBox *>("material_model");
        check(law && !law->isEditable() && law->findData("Ogden") >= 0, "Missing material law selector");
        law->setCurrentIndex(law->findData("Ogden"));
        auto *mu = scroll->widget()->findChild<QWidget *>("mu");
        check(mu && mu->findChildren<QLineEdit *>().size() == 1 && !selectedHasIssue(), "Scalar Ogden modulus");
        const auto actions = mu->findChildren<QToolButton *>();
        check(actions.size() == 2 && !actions.first()->isEnabled(), "Keep the last Ogden term");
        actions.last()->click();
        check(get(editor.document(), params + "/mu") == QJsonArray{.482, 0.} &&
                  get(editor.document(), params + "/alpha") == QJsonArray{2., 2.} && !selectedHasIssue(),
              "Appending a modulus must append its exponent");
        editor.undo();
        check(get(editor.document(), params + "/mu") == .482 &&
                  get(editor.document(), params + "/alpha") == QJsonArray{2.},
              "Undo both Ogden coefficients together");
        editor.setDocument(put(editor.document(), params + "/alpha", QJsonArray{2., 3.}), directory.absolutePath());
        editor.selectPath(materials + "/0");
        check(selectedHasIssue() && tree->currentItem()->toolTip(0).contains("Ogden"), "Unequal Ogden lists");
    }
    {
        const auto geometry = section(empty, "geometry") + "/children";
        const auto partPath = geometry + "/0";
        const auto entries = partPath + "/children";
        const auto loads = section(empty, "loads") + "/children";
        auto part = node("part", "body", "OffsetBoundaryPart");
        const auto instance = node("instance", "body-1");
        const auto outer = node("surface", {}, "bsp_cylinder");
        for (const auto &children : {QJsonArray{instance}, QJsonArray{instance, outer}})
        {
            part["children"] = children;
            editor.setDocument(put(empty, geometry, QJsonArray{part}), directory.absolutePath());
            editor.selectPath(partPath);
            for (auto *action : scroll->widget()->findChildren<QAction *>())
            {
                if (action->data() == "cpgeo_cylinder")
                {
                    action->trigger();
                    break;
                }
            }
            const auto added = get(editor.document(), entries).toArray();
            check(added.size() == children.size() + 1 &&
                      added.last()["params"]["fix_end_caps"] == QJsonValue(children.size() == 1),
                  "A new CPGEO cylinder should default to fixed ends only at surface index zero");
        }
        const auto cavity = put(node("surface", {}, "cpgeo_cylinder"), "/params/fix_end_caps", false);
        part["children"] = QJsonArray{instance, outer, cavity};
        auto model = put(empty, geometry, QJsonArray{part, node("part", "box", "BoxPart")});
        {
            editor.setDocument(model, directory.absolutePath());
            editor.selectPath(partPath);
            const auto sets = [&] { return scroll->widget()->findChild<QTreeWidget *>("partSets"); };
            const auto sameName = sets()->findItems("surface_1_All", Qt::MatchExactly | Qt::MatchRecursive);
            check(sameName.size() == 2, "Expected matching surface and node set names");
            QObject context;
            QList<QStringList> changes;
            QObject::connect(&editor, &DefinitionEditor::partSetSelected, &context,
                             [&](const QString &part, const QString &kind, const QString &name)
                             { changes.append(QStringList{part, kind, name}); });
            sets()->setCurrentItem(sameName.last());
            editor.setLanguage(false);
            check(sets()->currentItem() && sets()->currentItem()->data(0, Qt::UserRole) == "node" &&
                      sets()->currentItem()->text(0) == "surface_1_All" && changes.size() == 1 &&
                      changes.last() == QStringList{"body", "node", "surface_1_All"},
                  "Refresh lost the set type or unnecessarily rebuilt the highlight");
            auto reduced = part;
            reduced["children"] = QJsonArray{instance, outer};
            editor.replacePart(0, reduced);
            check(sets() && !sets()->currentItem() && changes.size() == 2 &&
                      changes.last() == QStringList{"body", "", ""},
                  "Removing the selected set must clear the preview exactly once");
            editor.undo();
            check(sets() && !sets()->currentItem() && changes.size() == 2,
                  "Restoring a removed set should not resurrect a stale highlight");
            editor.setLanguage(true);
        }
        const auto updates = section(model, "updater");
        const auto configPath = updates + "/params/geometry/0";
        const auto penalties = configPath + "/constraints";
        const auto gap = penalties + "/4/params/min_distance";
        editor.setDocument(model, directory.absolutePath());
        editor.selectPath(updates);
        auto *create = scroll->widget()->findChild<QMenu *>();
        check(create && create->actions().size() == 1, "Missing offset updater target");
        create->actions().first()->trigger();
        const auto defaults = get(editor.document(), penalties).toArray();
        check(defaults.size() == 5 && defaults.at(1)["params"]["min_distance"].toArray().size() == 2 &&
                  defaults.at(3)["type"] == "InwardCurvatureRadius" &&
                  defaults.at(4)["type"] == "OffsetSurfaceMinThickness" && get(editor.document(), gap).isNull(),
              "Offset updater must include both thickness-based constraints");
        editor.selectPath(penalties);
        auto *matrix = scroll->widget()->findChild<QTableWidget *>("distanceMatrix");
        check(matrix && matrix->rowCount() == 2 && matrix->columnCount() == 2, "Missing distance matrix");
        const auto matrixPath = penalties + "/1/params/min_distance";
        matrix->item(0, 0)->setText("3.25");
        matrix->item(0, 0)->setText("invalid");
        check(matrix->item(0, 0)->text() == "3.25" && get(editor.document(), matrixPath + "/0/0") == 3.25,
              "Invalid distance must restore the last committed cell value");
        matrix->item(0, 1)->setText("7.5");
        check(get(editor.document(), matrixPath + "/0/1") == 7.5, "An invalid distance blocked another cell");
        auto *reset = matrix->parentWidget()->findChild<QPushButton *>();
        check(reset, "Missing distance matrix reset");
        reset->click();
        check(get(editor.document(), penalties) == defaults && matrix->item(0, 1)->text() == "2.5",
              "Reset must restore the displayed and saved distance matrix");
        auto *limits = scroll->widget()->findChild<QLabel *>("offsetLimits");
        auto *distance = scroll->widget()->findChild<QLineEdit *>("min_distance");
        check(limits && limits->text().contains("1.125") && distance && distance->placeholderText().contains("1.0"),
              "Default radius and clearance at thickness 0.5");
        emit distance->textEdited("2.75");
        auto changed = put(editor.document(), partPath + "/params/shell_thickness", .8);
        changed = put(changed, partPath + "/params/num_layers", 4);
        editor.setDocument(importDocument(changed, false).first, directory.absolutePath());
        editor.selectPath(penalties);
        limits = scroll->widget()->findChild<QLabel *>("offsetLimits");
        distance = scroll->widget()->findChild<QLineEdit *>("min_distance");
        check(limits && limits->text().contains("1.56") && distance && distance->text() == "2.75" &&
                  distance->placeholderText().contains("1.6"),
              "Total thickness drives the limits and explicit clearance survives reload");
        emit distance->textEdited("");
        check(get(editor.document(), gap).isNull(), "Clearing the override must restore automatic clearance");
        auto *margin = scroll->widget()->findChild<QLineEdit *>("margin");
        check(margin, "Missing curvature allowance");
        emit margin->textEdited("0.5");
        check(limits->text().contains("1.66"), "Curvature allowance must update the displayed limit");
        const auto imported = importDocument(put(changed, penalties, QJsonValue::Undefined), false).first;
        check(get(imported, penalties) == defaults, "Missing constraints must use the target part defaults");

        auto legacy = defaults;
        legacy.removeLast();
        legacy.removeLast();
        auto old = importDocument(put(changed, penalties, legacy), false).first;
        check(get(old, penalties) == legacy, "Preserve explicitly saved constraints");
        auto plain = node("part", "plain", "BoundaryPart");
        plain["children"] = QJsonArray{outer};
        editor.setDocument(put(old, geometry, QJsonArray{part, plain}), directory.absolutePath());
        editor.selectPath(penalties);
        auto *menu = scroll->widget()->findChild<QMenu *>();
        check(menu && !menu->actions().empty(), "Missing offset constraint actions");
        menu->actions().first()->trigger();
        check(get(editor.document(), penalties) == defaults, "Restore both missing offset terms");
        editor.selectPath(configPath);
        auto *target = scroll->widget()->findChild<QComboBox *>("part_name");
        check(target && target->findData("plain") >= 0, "Missing ordinary boundary target");
        target->setCurrentIndex(target->findData("plain"));
        check(get(editor.document(), penalties).toArray().size() == 3 &&
                  get(editor.document(), penalties + "/1/params/min_distance").toArray().size() == 1,
              "Ordinary boundary target must only retain general constraints");
        target = scroll->widget()->findChild<QComboBox *>("part_name");
        check(target && target->findData("body") >= 0, "Missing offset target");
        target->setCurrentIndex(target->findData("body"));
        check(get(editor.document(), penalties) == defaults, "Restore offset defaults after changing target");

        auto pressure = put(node("fea_component", "pressure", "Pressure"), "/params/instance_name", "body-1");
        pressure = put(pressure, "/params/surface_name", "surface_1_offset");
        auto fixed = put(node("fea_component", "fixed", "BoundaryCondition"), "/params/instance_name", "body-1");
        fixed = put(fixed, "/params/set_nodes_name", "surface_0_Bottom");
        auto contact = node("fea_component", "contact", "Contact");
        contact = put(contact, "/params/instance_name1", "body-1");
        contact = put(contact, "/params/surface_name1", "surface_1_All");
        contact = put(contact, "/params/instance_name2", "box-1");
        contact = put(contact, "/params/surface_name2", "surface_xmin");
        model = put(model, loads, QJsonArray{pressure, fixed, contact});

        using morphopt::model::rearrange;
        const morphopt::model::Path list(entries.toStdString());
        auto task = fromQt(model);
        rearrange(task, list, 0, -1);
        const auto detached = toQt(task);
        check(get(detached, loads + "/0/params/surface_name") == "" &&
                  get(detached, loads + "/1/params/set_nodes_name") == "" &&
                  get(detached, loads + "/2/params/surface_name1") == "" &&
                  get(detached, loads + "/2/params/surface_name2") == "surface_xmin",
              "Removing an instance must clear the sets belonging to that instance");

        task = fromQt(model);
        rearrange(task, list, 1, 2);
        const auto swapped = toQt(task);
        check(get(swapped, loads + "/0/params/surface_name") == "" &&
                  get(swapped, loads + "/1/params/set_nodes_name") == "surface_1_Bottom",
              "Moved surfaces must keep valid end sets and lose unavailable offsets");

        task = fromQt(model);
        rearrange(task, list, 1, -1);
        morphopt::model::insert(task, list.parent_pointer(), fromQt(outer));
        const auto added = toQt(task);
        check(get(added, loads + "/0/params/surface_name") == "" &&
                  get(added, loads + "/1/params/set_nodes_name") == "",
              "A replacement surface must not inherit the old pressure or boundary condition");
        check(get(added, loads + "/2/params/surface_name1") == "surface_0_All" &&
                  get(added, loads + "/2/params/surface_name2") == "surface_xmin",
              "Only the contact side on the edited part should move");

        editor.setDocument(put(added, loads + "/0/params/surface_name", "surface_0_offset"), directory.absolutePath());
        editor.selectPath(loads + "/0");
        check(tree->currentItem() && tree->currentItem()->toolTip(0).contains("surface_0_offset"),
              "An invalid pressure surface must be identified in the model tree");
        editor.selectPath(loads + "/1");
        check(tree->currentItem()->data(0, Qt::UserRole + 2).toBool() &&
                  tree->currentItem()->toolTip(0).contains("fixed"),
              "A cleared boundary node set must be reported");
        auto *card = scroll->widget()->findChild<QGroupBox *>(loads + "/1");
        auto *nodes = card ? card->findChild<QComboBox *>("set_nodes_name") : nullptr;
        check(nodes && nodes->findData("surface_0_Bottom") < 0 && nodes->findData("surface_1_Bottom") >= 0,
              "Only the cylinder with fixed caps should provide end sets");
        nodes->setCurrentIndex(nodes->findData("surface_1_Bottom"));
        check(!tree->currentItem()->data(0, Qt::UserRole + 2).toBool(), "Reselecting a valid set clears the issue");
        editor.undo();
        check(get(editor.document(), loads + "/1/params/set_nodes_name") == "",
              "Undo must restore the empty selection");
    }
    editor.setDocument(empty, directory.absolutePath());
    check(!editor.issues().empty() && !editor.canUndo(), "Fresh definition state");
    auto key = child("/values", "A/B~");
    auto added = put(empty, key, 3);
    check(get(added, key).toInt() == 3, "Escaped map key");
    check(get(put(added, key, QJsonValue::Undefined), key).isUndefined(), "Removed key");
    for (bool topology : {false, true})
    {
        QTimer::singleShot(0,
                           [topology]
                           {
                               auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                               check(dialog, "Quick start did not open");
                               auto *method = dialog->findChild<QComboBox *>("method");
                               auto *create = dialog->findChild<QPushButton *>("create");
                               check(method && create, "Incomplete quick start controls");
                               if (topology)
                               {
                                   method->setCurrentIndex(1);
                               }
                               check(create->isEnabled(), "Invalid quick start defaults");
                               create->click();
                           });
        auto generated = quickStart(nullptr, topology);
        editor.setDocument(generated, directory.absolutePath());
        check(editor.issues().isEmpty(), "Quick start issue " + editor.issues().join(", "));
        const auto body = get(generated, section(generated, "geometry") + "/children/0");
        check(body["params"]["type"] == QString(topology ? "BoxPart" : "BoundaryPart"), "Incorrect design method");
        check(names(generated, "case").size() == 1, "Quick start load cases");
        if (!topology)
        {
            auto options = generated.value("quickstart").toObject();
            QJsonObject goal{{"kind", "workspace_plane"},
                             {"workspace_channels", QJsonArray{1, 2}},
                             {"workspace_pressure_kpa", 60.},
                             {"gauss_order", 3},
                             {"weight", 1.}};
            options["objectives"] = QJsonArray{goal};
            auto workspace = toQt(morphopt::model::quick_document(fromQt(options), false));
            check(names(workspace, "case").size() == 12, "Planar workspace");
            auto goals = options.value("objectives").toArray();
            goals.append(QJsonObject{
                {"kind", "contact"}, {"weight", 1.}, {"target", 5.}, {"pressures_kpa", QJsonObject{{"1", 60.}}}});
            options["objectives"] = goals;
            auto contact = toQt(morphopt::model::quick_document(fromQt(options), false));
            const auto variables = get(contact, section(contact, "objective") + "/params/objective_function/variables");
            check(variables["loss_0"]["loads"].toArray().size() == 2 &&
                      variables["loss_1"]["source"].toString().contains("assemble_rgc_force"),
                  "Mixed workspace and contact objectives");
        }
    }
}
catch (const std::exception &error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
