#include "model/definition.h"
#include "model/quickstart.h"
#include "widgets/definition_quickstart.h"
#include "widgets/definition_editor.h"

#include <QApplication>
#include <QDir>
#include <QDialog>
#include <QComboBox>
#include <QPushButton>
#include <QTimer>
#include <QFile>
#include <QJsonDocument>
#include <QLineEdit>
#include <QListWidget>
#include <QToolButton>
#include <QScrollArea>
#include <QTabWidget>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QSettings>
#include <QTreeWidget>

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
}

int main(int argc, char **argv)
{
    using namespace morphopt::ui;
    using namespace morphopt::ui::definition;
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
        QFile file(directory.filePath(name));
        check(file.open(QIODevice::ReadOnly), file.errorString());
        const auto document = QJsonDocument::fromJson(file.readAll()).object();
        editor.setDocument(document, directory.absolutePath());
        auto *root = tree->topLevelItem(0);
        check(root && !tree->currentItem() && root->childCount() == 3, "Controller navigation");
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
        emit history->itemDoubleClicked(history->item(1));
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
            auto invalid = put(document, variable + "/loads", QJsonArray{QJsonArray{"pressure_1", 1}});
            editor.setDocument(invalid, directory.absolutePath());
            check(!editor.issues().isEmpty(), "Invalid Jacobian column");
        }
        if (name == "03_bending_actuator.morph")
        {
            const auto updater = section(document, "updater") + "/params/geometry/0";
            const auto invalid = put(document, updater + "/update_strategy/params/weight_change_limit", 1);
            editor.setDocument(invalid, directory.absolutePath());
            check(!editor.issues().isEmpty() && editor.diagnostics().first().first == updater,
                  "Invalid adaptive strategy");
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
            auto workspace = quickDocument(options, false);
            check(names(workspace, "case").size() == 12, "Planar workspace");
            auto goals = options.value("objectives").toArray();
            goals.append(QJsonObject{
                {"kind", "contact"}, {"weight", 1.}, {"target", 5.}, {"pressures_kpa", QJsonObject{{"1", 60.}}}});
            options["objectives"] = goals;
            auto contact = quickDocument(options, false);
            const auto variables = get(contact, section(contact, "objective") + "/params/objective_function/variables");
            check(variables["loss_0"]["loads"].toArray().size() == 2 &&
                      variables["loss_1"]["source"].toString().contains("assemble_rgc_force"),
                  "Mixed workspace and contact objectives");
        }
    }
}
