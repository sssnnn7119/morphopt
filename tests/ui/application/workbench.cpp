#include "application/definitions.h"
#include "application/kernel.h"
#include "main_window.h"
#include "model/definition.h"
#include "model/loaders.h"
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
#include <QLineEdit>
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

int main(int argc, char **argv)
{
    using namespace morphopt::ui;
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
                    kind->setCurrentIndex(kind->findData("workspace_plane"));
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
                               check(dialog && dialog->detailedText() == "load_B\nload_A" &&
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
        if (button->text().endsWith(" 个问题"))
        {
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
    const auto callback = QString::fromLatin1(R"PY(
"""def missing(x):
    return x"""
def objective(
    responses: dict[str, object],
) -> float:
    """A multi-line
    callback description."""
    val = (
        responses["load_case_1"]  # commented parenthesis )
    )
    return val
)PY");
    const auto location = definition::inspectCallback(callback, "objective", 10);
    check(location.line == 9 && location.argument == "responses" && location.indentation == "    " &&
              definition::inspectCallback(callback, "objective", 20).line == 12 &&
              !definition::inspectCallback(callback, "missing").error.isEmpty(),
          "Offline snippet placement lost the callback signature or multiline expression");
    const auto task = root.filePath("offline.morph");
    exportTask(task, editor->document(), QFileInfo(QString::fromLocal8Bit(argv[1])).absolutePath());
    const auto portable = readTask(task);
    check(portable.source.contains("morphopt_assets/bending_objective.py") &&
              QFileInfo::exists(root.filePath("morphopt_assets/bending_objective.py")),
          "Offline save did not copy the Python objective");
    tabs->setCurrentIndex(1);
    auto *source = qobject_cast<QPlainTextEdit *>(tabs->currentWidget());
    check(source && source->isReadOnly() && source->toPlainText().startsWith("{\n  \"label\":"),
          "Read-only source lost the task's order");
    check(source->toPlainText().contains("\"penalty_threshold_h\": 1.5") &&
              source->toPlainText().contains("\"generated_by\": {}") && source->toPlainText().contains("\"E\": 1.0") &&
              source->toPlainText().contains(QFileInfo(QString::fromLocal8Bit(argv[1])).absolutePath()),
          "The read-only model must expose defaults and the resolved asset path");
    const auto expanded = QJsonDocument::fromJson(source->toPlainText().toUtf8()).object();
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
    const auto directory = QFileInfo(QString::fromLocal8Bit(argv[1])).absoluteDir();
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
}
