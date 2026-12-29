#include "application/definitions.h"
#include "application/kernel.h"
#include "main_window.h"
#include "application/editor_bindings.h"
#include "widgets/case_deletion.h"
#include "widgets/definition_editor.h"
#include "widgets/definition_quickstart.h"
#include "widgets/file_dialogs.h"

#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>

#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace
{
    void check(bool ok, const char *failure)
    {
        if (!ok)
        {
            throw std::runtime_error(failure);
        }
    }

    template <class T> T *visible(QWidget *parent, const QString &name)
    {
        for (auto *control : parent->findChildren<T *>(name))
        {
            if (control->isVisibleTo(parent))
            {
                return control;
            }
        }
        throw std::runtime_error("Missing control " + name.toStdString());
    }
}

int main(int argc, char **argv) try
{
    using namespace morphopt::gui;
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir root;
    check(root.isValid() && argc == 2, "Expected an example and a temporary workspace");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root.path());
    app.setOrganizationName("MorphOptUI");
    app.setApplicationName("ui");
    QSettings().setValue("language", "zh-CN");

    // Clicking Generate must commit the focused spin box, even without a focus change.
    for (bool workspace : {false, true})
    {
        QTimer::singleShot(
            0,
            [workspace]
            {
                auto *dialog = QApplication::activeModalWidget();
                auto *method = visible<QComboBox>(dialog, "method");
                auto *length = visible<QDoubleSpinBox>(dialog, "total_length");
                auto *create = visible<QPushButton>(dialog, "create");
                auto *cell = visible<QTableWidget>(dialog, "layers")->item(0, 0);
                cell->setText("");
                length->setValue(120.);
                check(!create->isEnabled(), "Invalid layers must prevent creation");
                cell->setText("80");
                length->setValue(120.);
                check(cell->text().toDouble() == 120. && create->isEnabled(),
                      "Editing total length did not scale the layers");
                method->setCurrentIndex(1);
                auto *domain = visible<QDoubleSpinBox>(dialog, "length");
                domain->setValue(125.5);
                auto *topology = visible<QComboBox>(dialog, "objectiveKind");
                check(topology->itemData(0) == "stiffness" && topology->itemData(1) == "bend", "Topology goal order");
                method->setCurrentIndex(0);
                check(length->value() == 120. && domain->value() == 125.5,
                      "Shape and topology lengths must be independent");
                auto *kind = visible<QComboBox>(dialog, "objectiveKind");
                const QStringList kinds{"bend",
                                        "contact",
                                        "extend",
                                        "twist",
                                        "workspace_plane",
                                        "workspace_pose",
                                        "workspace_rotation",
                                        "workspace_space"};
                check(kind->count() == kinds.size(), "Missing shape objectives");
                for (int i = 0; i < kinds.size(); ++i)
                {
                    check(kind->itemData(i) == kinds.at(i), "Shape goal order changed");
                }
                if (workspace)
                {
                    auto *layers = visible<QTableWidget>(dialog, "layers");
                    layers->item(0, 1)->setText("3");
                    kind = visible<QComboBox>(dialog, "objectiveKind");
                    kind->setCurrentIndex(kind->findData("workspace_plane"));
                    auto *channels = visible<QListWidget>(dialog, "workspaceChannels");
                    check(channels->count() == 3, "Missing workspace channels");
                    channels->item(2)->setCheckState(Qt::Checked);
                    check(channels->item(2)->checkState() == Qt::Unchecked, "Allowed too many workspace drives");
                    channels->item(0)->setCheckState(Qt::Unchecked);
                    channels->item(2)->setCheckState(Qt::Checked);
                    kind = visible<QComboBox>(dialog, "objectiveKind");
                    kind->setCurrentIndex(kind->findData("workspace_space"));
                    kind = visible<QComboBox>(dialog, "objectiveKind");
                    kind->setCurrentIndex(kind->findData("workspace_plane"));
                    channels = visible<QListWidget>(dialog, "workspaceChannels");
                    check(channels->item(0)->checkState() == Qt::Unchecked, "Lost drive order on dimension change");
                    auto *renamed = layers->cellWidget(0, 7)->findChild<QLineEdit *>("channel1");
                    renamed->setText("4");
                    emit renamed->textEdited("4");
                    layers->item(0, 1)->setText("");
                    check(!create->isEnabled(), "Missing cavity count must prevent generation");
                    layers->item(0, 1)->setText("3");
                    check(layers->cellWidget(0, 7)->findChild<QLineEdit *>("channel1")->text() == "4",
                          "Clearing the cavity count lost a channel");
                    channels = visible<QListWidget>(dialog, "workspaceChannels");
                    check(channels->item(1)->checkState() == Qt::Checked &&
                              channels->item(0)->checkState() == Qt::Checked, "Stale drive after channel change");
                    auto *pressure = visible<QDoubleSpinBox>(dialog, "workspace_pressure_kpa");
                    pressure->setValue(125.5);
                    auto *order = visible<QSpinBox>(dialog, "gauss_order");
                    order->findChild<QLineEdit *>()->setText("4");
                }
                else
                {
                    auto *pressure = visible<QDoubleSpinBox>(dialog, "pressure_1");
                    check(pressure->decimals() == 1 && pressure->singleStep() == 5. && !pressure->keyboardTracking(),
                          "Pressure editing settings");
                    pressure->findChild<QLineEdit *>()->setText("85.5 kPa");
                }
                check(create->isEnabled(), "Cannot create a valid task");
                create->click();
            });
        const auto task = quickStart(nullptr, true);
        const auto goal = task["quickstart"]["objectives"][0];
        check(task["quickstart"]["length"].toDouble() == 120., "Lost shape length");
        if (workspace)
        {
            check(goal["workspace_pressure_kpa"] == 125.5 && goal["gauss_order"] == 4,
                  "Lost boundary integration edits");
        }
        else
        {
            check(goal["pressures_kpa"]["1"] == 85.5, "Lost pending pressure edit");
        }
    }

    FileDialog picker(nullptr, "Save", root.path(), true);
    check(picker.testOption(QFileDialog::DontUseNativeDialog) && picker.testOption(QFileDialog::DontConfirmOverwrite) &&
              picker.fileMode() == QFileDialog::AnyFile && picker.labelText(QFileDialog::FileName) == "文件名：",
          "Missing translated save controls");
    auto *up = picker.findChild<QToolButton *>("toParentButton");
    check(up && !up->icon().isNull() && up->property("buttonLayout") == "navigation", "Missing file picker navigation");
    const auto savePath = root.filePath("table");
    QTimer::singleShot(0,
                       []
                       {
                           auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                           check(dialog, "Missing save dialog");
                           dialog->selectNameFilter("NumPy (*.npz)");
                           emit dialog->filterSelected("NumPy (*.npz)");
                           static_cast<QDialog *>(dialog)->accept();
                       });
    const auto chosen = FileDialog::getSaveFileName(nullptr, "Save", savePath, "CSV (*.csv);;NumPy (*.npz)");
    check(chosen == savePath + ".npz", "Saving with another format must change the suffix");
    for (const auto reply : {QMessageBox::Yes, QMessageBox::No, QMessageBox::Cancel})
    {
        QTimer::singleShot(0,
                           [reply]
                           {
                               auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                               check(dialog && dialog->button(reply) && dialog->detailedText() == "load_B\nload_A" &&
                                         dialog->defaultButton() == dialog->button(QMessageBox::No),
                                     "Case cleanup must preserve order and offer to keep cases");
                               dialog->button(reply)->click();
                           });
        const auto answer = confirmCaseCleanup(nullptr, {"load_B", "load_A"}, true);
        check(reply == QMessageBox::Cancel ? !answer.has_value() : answer == (reply == QMessageBox::Yes),
              "Incorrect cleanup selection");
    }

    qputenv("MORPHOPT_EXECUTABLE", root.filePath("no-kernel").toUtf8());
    qputenv("MORPHOPT_PYTHON", root.filePath("no-interpreter").toUtf8());
    MainWindow window;
    auto *editor = window.findChild<DefinitionEditor *>();
    auto *tree = editor->findChild<QTreeWidget *>("modelTree");
    auto *tabs = editor->findChild<QTabWidget *>();
    const auto errors = editor->diagnostics();
    check(!errors.empty(), "Expected blank task diagnostics");
    for (auto *button : window.findChildren<QToolButton *>())
    {
        if (button->objectName() == "modelProblems")
        {
            check(button->text().contains(errors.first().second) && button->toolTip().contains(errors.first().second),
                  "The problem button must show the first diagnostic");
            button->click();
        }
    }
    auto *problems = window.findChild<QDialog *>("modelProblemsDialog");
    check(problems, "Problem list did not open");
    auto *list = problems->findChild<QTreeWidget *>();
    check(list->topLevelItemCount() == errors.size(), "Problem and tree counts differ");
    auto *entry = list->topLevelItem(1);
    const auto pointer = entry->data(0, Qt::UserRole).toString();
    emit list->itemClicked(entry, 1);
    check(tree->currentItem()->data(0, Qt::UserRole) == pointer, "Problem did not select the matching tree path");

    check(tree->currentItem()->toolTip(0).contains(entry->text(1)), "Missing problem hint on the model tree");
    window.loadDefinition(QString::fromLocal8Bit(argv[1]));
    auto *run = window.findChild<QPushButton *>("primary");
    check(run && !run->isEnabled() && run->toolTip().contains("MORPHOPT_EXECUTABLE") && editor->issues().isEmpty(),
          "An offline task must be editable without enabling optimization");
    check(missingTorchRuntime("dyld[45]: Library not loaded: @rpath/libtorch_cpu.dylib\n  Referenced from: solver") ==
                  "Torch" &&
              missingTorchRuntime("ModuleNotFoundError: No module named 'torch'") == "Torch" &&
              missingTorchRuntime(
                  "error while loading shared libraries: libtorchfea.so: cannot open shared object file") == "TorchFEA",
          "Missing Torch runtime was not identified");
    check(missingTorchRuntime("error while loading shared libraries: libz.so: cannot open shared object file")
                  .isEmpty() &&
              missingTorchRuntime("torch.cuda.OutOfMemoryError: CUDA out of memory\n/lib/libtorch_cuda.so").isEmpty() &&
              missingTorchRuntime("ImportError: libtorch.so: undefined symbol: foo").isEmpty(),
          "An unrelated solver error was incorrectly hidden");
#ifdef Q_OS_LINUX
    // An executable can exist even when the dynamic loader cannot start the solver.
    {
        QFile kernel(root.filePath("morphopt"));
        const QByteArray script = "#!/bin/sh\n"
                                  "echo 'morphopt: error while loading shared libraries: libtorch.so: "
                                  "cannot open shared object file: No such file or directory' >&2\nexit 127\n";
        check(kernel.open(QIODevice::WriteOnly) && kernel.write(script) == script.size() &&
                  kernel.setPermissions(QFile::ReadOwner | QFile::ExeOwner),
              "Cannot prepare the missing Torch fixture");
        kernel.close();
        const auto previous = qgetenv("MORPHOPT_EXECUTABLE");
        qputenv("MORPHOPT_EXECUTABLE", kernel.fileName().toUtf8());
        const auto document = editor->document();
        window.loadDefinition(QString::fromLocal8Bit(argv[1]));
        check(run->isEnabled(), "A present kernel must allow a launch attempt");
        run->click();
        auto *solver = window.findChild<QProcess *>(QString{}, Qt::FindDirectChildrenOnly);
        QElapsedTimer timer;
        timer.start();
        while (!window.findChild<QMessageBox *>() && !timer.hasExpired(5000))
        {
            app.processEvents();
            QThread::msleep(5);
        }
        app.processEvents();
        const auto notices = window.findChildren<QMessageBox *>();
        check(notices.size() == 1 && notices.first()->isVisible() && !notices.first()->isModal() &&
                  notices.first()->icon() == QMessageBox::Information && notices.first()->text().contains("Torch") &&
                  !notices.first()->text().contains("libtorch.so") && notices.first()->detailedText().isEmpty(),
              "Expected one non-modal Torch notice without the loader diagnostic");
        check(solver && solver->state() == QProcess::NotRunning && editor->document() == document &&
                  window.findChild<QTabBar *>("pages")->currentIndex() == 0 &&
                  !window.findChild<QPlainTextEdit *>("console")->toPlainText().contains("libtorch.so"),
              "Missing Torch changed the task, left a process running or printed a loader error");
        notices.first()->accept();
        app.sendPostedEvents(nullptr, QEvent::DeferredDelete);
        qputenv("MORPHOPT_EXECUTABLE", previous);
        window.loadDefinition(QString::fromLocal8Bit(argv[1]));
    }
#endif
    const QString callback = QStringLiteral("\n"
                                            "\"\"\"def missing(x):\n"
                                            "    return x\"\"\"\n"
                                            "def objective(\n"
                                            "    responses: dict[str, object],\n"
                                            ") -> float:\n"
                                            "    \"\"\"A multi-line\n"
                                            "    callback description.\"\"\"\n"
                                            "    val = (\n"
                                            "        responses[\"load_case_1\"]  # commented parenthesis )\n"
                                            "    )\n"
                                            "    return val\n");
    for (const auto &code : {callback, QString(callback).replace("\n", "\r\n")})
    {
        const auto location = definition::inspectCallback(code, "objective", 10);
        check(location.error.isEmpty(), "Offline callback definition not found");
        check(location.argument == "responses", "Offline callback lost the first parameter");
        check(location.indentation == "    ", "Offline callback lost the body indentation");
        check(location.line == 9, "Insert before the multiline statement at line 9");
        check(definition::inspectCallback(code, "objective", 20).line == 12, "Insert before the return at line 12");
        check(!definition::inspectCallback(code, "missing").error.isEmpty(), "A docstring cannot define a callback");
    }
    const auto task = root.filePath("offline.morph");
    const auto directory = QFileInfo(QString::fromLocal8Bit(argv[1])).absoluteDir();
    exportTask(task, editor->document(), directory.absolutePath());
    const auto portable = readTask(task);
    check(portable.source.contains("morphopt_assets/bending_objective.py") &&
              QFileInfo::exists(root.filePath("morphopt_assets/bending_objective.py")),
          "Offline save did not copy the Python objective");
    tabs->setCurrentIndex(1);
    auto *source = qobject_cast<QPlainTextEdit *>(tabs->currentWidget());
    check(source && source->isReadOnly() && source->toPlainText().startsWith("{\n  \"label\":"),
          "Read-only source lost the task's order");
    check(source->toPlainText().contains("\"penalty_threshold_h\": 1.5") &&
              source->toPlainText().contains("\"generated_by\": {}") && source->toPlainText().contains("\"E\": 1.0"),
          "The read-only model must expose defaults");
    const auto expanded = QJsonDocument::fromJson(source->toPlainText().toUtf8()).object();
    const auto functionPath = definition::section(expanded, "objective") + "/params/objective_function";
    const QFileInfo asset(definition::get(expanded, functionPath + "/variables/objective/file").toString());
    check(asset.isAbsolute() && std::filesystem::equivalent(asset.filesystemFilePath(),
                                                            directory.filesystemAbsolutePath() / "bending_objective.py"),
          "The read-only model must resolve the Python file to the original asset");
    const auto [restored, notices] = definition::importDocument(expanded, true);
    check(notices.isEmpty() && restored == expanded,
          "Archiving the full material model must preserve inactive coefficients without warnings");
    tabs->setCurrentIndex(2);
    auto *assets = tabs->currentWidget()->findChild<QTreeWidget *>();
    auto *script = tabs->currentWidget()->findChild<QPlainTextEdit *>();
    check(assets && assets->currentItem() &&
              assets->currentItem()->toolTip(0) == "morphopt_assets/bending_objective.py",
          "Missing scripted objective in the asset browser");
    check(script && script->isReadOnly() && script->toPlainText().contains("import torchfea"),
          "Missing Python preview");
    check(!editor->isModified(), "Opening previews must not modify a task");
    auto imported = editor->document();
    imported["future_option"] = 1;
    imported["label"] = "Partial task";
    writeJson(root.filePath("future.morph"), imported);
    window.loadDefinition(root.filePath("future.morph"));
    auto *warning = window.findChild<QMessageBox *>();
    check(editor->document()["label"] == "Partial task" && !editor->document().contains("future_option") && warning &&
              warning->detailedText().contains("future_option"),
          "Supported content must load before presenting import notices");
    warning->accept();

    // The tree uses cascaded CAD menus. The definition card opens a separate type picker.
    DefinitionEditor cad;
    const auto gripper = readTask(directory.filePath("05_gripper.morph"));
    cad.setDocument(gripper.document, directory.absolutePath());
    cad.resize(1120, 800);
    cad.show();
    cad.selectName("gripper");
    app.processEvents();
    auto *cadTree = cad.findChild<QTreeWidget *>("modelTree");
    auto *part = cadTree->currentItem();
    check(part && part->text(0).contains("CADPart"), "Missing selected CAD part");
    auto actionLabels = [](QMenu *menu)
    {
        QStringList labels;
        for (auto *action : menu->actions())
        {
            if (!action->isSeparator())
            {
                labels << action->text();
            }
        }
        return labels;
    };
    bool opened = false;
    QTimer::singleShot(0, &cad,
                       [&]
                       {
                           auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                           check(menu && actionLabels(menu).mid(0, 6) ==
                                             QStringList{"添加实例", "添加基本体", "添加布尔运算", "添加变换",
                                                         "导入 STEP…", "转换为 BoundaryPart"},
                                 "Unexpected CAD tree actions");
                           check(menu->actions().at(2)->menu()->actions().size() == 6 &&
                                     menu->actions().at(3)->menu()->actions().size() == 3 &&
                                     menu->actions().at(4)->menu()->actions().size() == 4,
                                 "Incorrect CAD feature groups");
                           opened = true;
                           menu->close();
                       });
    emit cadTree->customContextMenuRequested(cadTree->visualItemRect(part).center());
    check(opened, "CAD tree menu unavailable");
    bool cardMenu = false;
    for (auto *menu : cad.findChildren<QMenu *>())
    {
        cardMenu |= actionLabels(menu) == QStringList{"基本体", "布尔运算", "变换", "导入 STEP"};
    }
    check(cardMenu, "Incorrect CAD feature picker order");
    cad.selectPath(definition::section(cad.document(), "materials"));
    app.processEvents();
    for (const auto &key : {"part_name", "material_model"})
    {
        const auto *selection = visible<QComboBox>(&cad, key);
        check(selection && !selection->currentText().isEmpty() &&
                  selection->width() >= selection->fontMetrics().horizontalAdvance(selection->currentText()) + 16,
              "Material selection must show the selected value and the dropdown arrow");
    }

    const auto objectivePath = definition::section(cad.document(), "objective");
    const auto legacyTask = definition::put(cad.document(), objectivePath + "/params/objective_terms",
                                            QJsonArray{QJsonObject{{"type", "custom_loss"}, {"body", "return 123"}}});
    cad.setDocument(legacyTask, directory.absolutePath());
    cad.selectPath(objectivePath);
    app.processEvents();
    auto *legacy = visible<QPlainTextEdit>(&cad, "legacyCallback");
    check(legacy && legacy->isReadOnly() && legacy->toPlainText() == "return 123" &&
              cad.issues().join(" ").contains("旧版 Python 目标"),
          "Legacy callbacks must be readable and flagged for migration");

    DefinitionEditor history;
    history.resize(1024, 720);
    history.show();
    history.selectPath("/root");
    app.processEvents();
    auto *line = visible<QLineEdit>(&history, "label");
    auto *model = history.findChild<QTreeWidget *>("modelTree");
    const auto press = [](QWidget *target, Qt::Key key, Qt::KeyboardModifiers mods, const QString &text = {})
    {
        QKeyEvent event(QEvent::KeyPress, key, mods, text);
        QApplication::sendEvent(target, &event);
    };
    line->setFocus();
    line->end(false);
    press(line, Qt::Key_A, Qt::NoModifier, "a");
    press(line, Qt::Key_B, Qt::NoModifier, "b");
    const auto first = line->text();
    check(history.historySize() == 2 && first.endsWith("ab"), "Typing was not grouped into one edit");
    press(line, Qt::Key_Return, Qt::NoModifier);
    press(line, Qt::Key_C, Qt::NoModifier, "c");
    check(history.historySize() == 3 && history.document()["label"] == first + "c", "Return did not finish editing");
    press(model, Qt::Key_Z, Qt::ControlModifier);
    check(history.document()["label"] == first && history.findChild<QToolButton *>("redoEdit")->isEnabled(),
          "The tree must undo one document edit");
    line = visible<QLineEdit>(&history, "label");
    line->setFocus();
    line->end(false);
    press(line, Qt::Key_D, Qt::NoModifier, "d");
    press(line, Qt::Key_Z, Qt::ControlModifier);
    check(line->isUndoAvailable() == false && line->isRedoAvailable() && line->text() == first &&
              history.document()["label"] == first, "Local undo must take precedence");

    // A cleared case must lead to a repairable diagnostic on the retained term.
    {
        using namespace definition;
        auto task = readTask(directory.filePath("03_bending_actuator.morph")).document;
        const auto objective = section(task, "objective") + "/params";
        const auto casePath = section(task, "steps") + "/params/step_values/load_case_1";
        const auto termPath = objective + "/objective_terms/0";
        const QJsonObject term{{"type", "displacement"}, {"step_name", "load_case_1"},
                               {"component", "ry"}, {"reference_point_name", "RP_1"}};
        task = put(task, objective, QJsonObject{{"objective_terms", QJsonArray{term}}});
        history.setDocument(task, directory.absolutePath());
        check(history.issues().isEmpty(), "Invalid load case fixture");
        const auto deleteCard = [&](const QString &path)
        {
            history.selectPath(path);
            auto *card = visible<QWidget>(&history, path);
            for (auto *button : card->findChildren<QToolButton *>())
            {
                if (button->property("actionRole") == "danger")
                {
                    check(button->isEnabled(), "Deletion of the last item is disabled");
                    button->click();
                    return;
                }
            }
            throw std::runtime_error("Missing deletion control");
        };
        QTimer::singleShot(0, &history, []
                           {
                               auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                               check(dialog && dialog->button(QMessageBox::No), "Missing keep-objectives choice");
                               dialog->button(QMessageBox::No)->click();
                           });
        deleteCard(casePath);
        const auto flagged = [&]
        {
            const auto issues = history.diagnostics();
            return issues.size() == 1 && issues.first().first == termPath;
        };
        check(flagged() && get(history.document(), termPath + "/step_name") == "",
              "Deleting a case left a runnable or uneditable displacement objective");
        history.undo();
        check(history.issues().isEmpty() && get(history.document(), casePath).isObject(),
              "Undo must restore both the load case and its references");
        history.redo();
        history.selectPath(termPath);
        auto *cases = visible<QComboBox>(&history, "step_name");
        cases->setCurrentIndex(cases->findData("load_case_2"));
        check(history.issues().isEmpty(), "Selecting a valid case did not repair the objective");
        auto *dof = visible<QComboBox>(&history, "component");
        dof->setCurrentIndex(0);
        check(flagged(), "Clearing the displacement component must prevent launching");
        history.setDocument(put(task, termPath + "/step_name", QJsonValue::Null), directory.absolutePath());
        check(flagged(), "A null load case bypassed validation");

        for (const auto &path : {section(task, "materials") + "/children/0",
                                 section(task, "geometry") + "/children/0/children/0"})
        {
            history.setDocument(task, directory.absolutePath());
            const auto kind = get(task, path)["kind"].toString();
            check(kind == "material" || kind == "instance", "Unexpected deletion fixture");
            deleteCard(path);
            check(names(history.document(), kind).isEmpty() && !history.issues().isEmpty(),
                  "Deleting the last item must expose missing definitions");
            history.undo();
            check(history.document() == task && history.issues().isEmpty(),
                  "Undo did not restore the deleted item and its references");
        }
    }

    auto taskWithJoint = DefinitionEditor::blankDocument();
    taskWithJoint = definition::put(taskWithJoint, definition::section(taskWithJoint, "loads") + "/children",
                                    QJsonArray{definition::node("fea_component", "joint", "SingleDoFJoint")});
    history.setDocument(taskWithJoint, root.path());
    history.selectName("load_case_1");
    auto *input = visible<QLineEdit>(&history, "1");
    emit input->textEdited("2.5");
    const auto values = definition::get(history.document(), definition::section(taskWithJoint, "steps") +
                                                              "/params/step_values/load_case_1/joint").toArray();
    check(values.size() == 10 && values[0] == 1. && values[1] == 2.5 && values.last() == 1.,
          "A single edit zeroed unrelated joint defaults");
    const auto issueCount = history.issues().size();
    emit input->textEdited("-");
    check(input->property("invalid").toBool() && history.issues().size() == issueCount + 1,
          "Uncommitted input must appear in the problem list");
    emit input->textEdited("2.5");
    check(history.issues().size() == issueCount, "Fixing an input left a stale diagnostic");

    auto twoParts = readTask(QString::fromLocal8Bit(argv[1])).document;
    const auto geometry = definition::section(twoParts, "geometry") + "/children";
    auto parts = definition::get(twoParts, geometry).toArray();
    auto second = parts.first().toObject();
    second["name"] = "second";
    parts.append(second);
    history.setDocument(definition::put(twoParts, geometry, parts), directory.absolutePath());
    history.selectName("surface_0_All", "second");
    auto *picked = model->currentItem();
    check(picked && picked->parent() && picked->parent()->data(0, Qt::UserRole + 1) == "second",
          "Picking a surface selected the first part with a matching name");
    history.selectPath(definition::section(twoParts, "solver"));
    auto *count = visible<QLineEdit>(&history, "workerCount");
    const auto before = history.issues().size();
    count->setText("0");
    emit count->editingFinished();
    check(history.issues().size() == before + 1 && count->text() == "0", "Invalid worker count was silently reset");
    count->setText("1");
    check(history.issues().size() == before, "Correcting worker count must re-enable assignment");
}
catch (const std::exception &error)
{
    std::cerr << "desktop/workbench: " << error.what() << '\n';
    return 1;
}
