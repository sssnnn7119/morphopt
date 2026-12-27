#include "postprocess/fea_archive.h"
#include "application/kernel.h"
#include <QProcess>
#include "widgets/analysis_export.h"
#include "widgets/analysis_page.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QLineEdit>
#include <QScrollBar>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QThread>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkXMLPolyDataReader.h>
#include <zip.h>

#include <cmath>
#include <stdexcept>

namespace
{
    using namespace morphopt::gui;

    void check(bool valid, const QString &message)
    {
        if (!valid)
        {
            throw std::runtime_error(message.toStdString());
        }
    }

    /// The fixture uses the same little-endian, length-prefixed records as a TorchFEA model.
    QByteArray integer(qint64 value)
    {
        return {reinterpret_cast<const char *>(&value), sizeof(value)};
    }

    QByteArray text(const QByteArray &value)
    {
        return integer(value.size()) + value;
    }

    QByteArray indices(std::initializer_list<qint64> values)
    {
        return integer(values.size()) + QByteArray(reinterpret_cast<const char *>(values.begin()), values.size() * 8);
    }

    QByteArray tensor(std::initializer_list<double> values, bool nodes = false)
    {
        return text("float64") + (nodes ? indices({4, 3}) : indices({qint64(values.size())})) +
               QByteArray(reinterpret_cast<const char *>(values.begin()), values.size() * 8);
    }

    void save(const QString &path, const QMap<QByteArray, QByteArray> &members)
    {
        auto *file = zip_open(path.toUtf8().constData(), ZIP_CREATE | ZIP_TRUNCATE, nullptr);
        check(file, path);
        for (auto it = members.cbegin(); it != members.cend(); ++it)
        {
            const auto &bytes = it.value();
            auto *source = zip_source_buffer(file, bytes.constData(), bytes.size(), 0);
            check(source && zip_file_add(file, it.key().constData(), source, 0) >= 0, path);
        }
        check(zip_close(file) == 0, path);
    }

    /// The base is fixed and the top node is coupled to the sole free RP coordinate, U3.
    void fixture(const QString &folder, bool extraLoads = false)
    {
        const auto zero = integer(0), one = integer(1);
        const auto block = text("solid") + text("C3D4") + one + indices({0, 1, 2, 3}) + one + text("soft") +
                           text("NeoHookeanLnJ") + tensor({.5}) + tensor({4.}) + zero + zero;
        const auto part = text("body") + tensor({0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1}, true) + one + one + block +
                          integer(2) + text("base") + indices({0, 1, 2}) + text("tip") + indices({3}) + one +
                          text("surface") + one + text("solid") + indices({0}) + one;
        const auto instance = text("A"), rp = text("RP"), load = text("load") + text("Pressure");
        auto loads = load + instance + text("surface");
        auto parameters = load + tensor({.04});
        const auto count = integer(extraLoads ? 4 : 1);
        if (extraLoads)
        {
            const auto pair = text("pair") + text("Contact"), self = text("self") + text("ContactSelf");
            const auto spring = text("spring") + text("SpringRpPoint");
            loads += pair + instance + instance + text("surface") + text("surface") + QByteArray(16, 0) + self +
                     instance + text("surface") + QByteArray(40, 0) + spring + rp;
            parameters += pair + tensor({1e-5, 40, -.4, -.85, 1.5, .9}) + self +
                          tensor({1e-5, 40, -.8, -.85, 1.5, .9}) + spring + tensor({10, 1, 2, 3});
        }
        const auto definition = one + part + one + instance + text("body") + text("None") + text("None") + one + rp +
                                tensor({0, 0, 1}) + count + loads + one + text("couple") + text("Couple") + instance +
                                text("tip") + rp + integer(2) + text("base") + text("BoundaryCondition") + instance +
                                text("base") + indices({0, 1, 2}) + text("pin") + text("BoundaryConditionRp") + rp +
                                indices({0, 1, 3, 4, 5});
        quint64 hash = 14695981039346656037ULL;
        for (const unsigned char c : definition)
        {
            hash = (hash ^ c) * 1099511628211ULL;
        }
        const auto id = QByteArray::number(hash, 16).rightJustified(16, '0');
        const auto step = text("bend") + count + parameters;
        const auto solver = QByteArray(72, 0) + one + text("cpu") + one + step + text("");
        save(folder + "/femodel_1.tfea",
             {{"format", "TorchFEA.Model.4"}, {"model_hash", id}, {"definition", definition}, {"solver", solver}});
        save(folder + "/result_bend_iter_1.tres", {{"format", "TorchFEA.StaticResult.2"},
                                                   {"model_hash", id},
                                                   {"work_condition", step},
                                                   {"gc", tensor({.1})},
                                                   {"status", text("pardiso") + text("cpu")}});
        QFile file(folder + "/load_cases.json");
        check(file.open(QIODevice::WriteOnly) && file.write("[\"bend\"]") == 8, file.errorString());
    }
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir root;
    const auto folder = root.filePath("log/femodel&results");
    check(root.isValid() && QDir().mkpath(folder), "Missing test directory");
    qputenv("MORPHOPT_EXECUTABLE", root.filePath("absent-kernel").toUtf8());
    qputenv("MORPHOPT_PYTHON", root.filePath("absent-python").toUtf8());
    fixture(folder);
    const auto model = folder + "/femodel_1.tfea", result = folder + "/result_bend_iter_1.tres";
    // Exercise both Abaqus paths through the isolated desktop worker.
    const auto exportDeck = [&](const QStringList &options)
    {
        QFile deck(root.filePath("model.inp"));
        QProcess process;
        process.start(desktopExecutable(), QStringList{"--worker", "inp", model, deck.fileName()} + options);
        const auto ok = process.waitForFinished(15000) && process.exitCode() == 0;
        check(ok && deck.open(QIODevice::ReadOnly), QString::fromUtf8(process.readAllStandardError()));
        return deck.readAll();
    };
    const auto parts = exportDeck({"--parts"});
    check(parts.contains("*ELEMENT, type=C3D4\n1, 1, 2, 3, 4") && parts.endsWith("*End Part\n"), "Missing part mesh");
    const auto job = exportDeck({"bend", "--linear"});
    check(job.contains("*HYPERELASTIC, neo hooke\n0.25, 0.5") && job.contains("*STEP, name=bend, nlgeom=NO") &&
              job.contains("A.surface, P, 0.04") && job.contains("RP, 1, 1, 0"),
          "Invalid case deck");
    const auto prefix = root.filePath("analysis");
    fea::analyze({{"model", model}, {"result", result}, {"case", "bend"}}, prefix);
    vtkNew<vtkXMLPolyDataReader> reader;
    reader->SetFileName((prefix + ".vtp").toUtf8().constData());
    reader->Update();
    auto *mesh = reader->GetOutput();
    check(mesh->GetNumberOfPoints() == 4 && mesh->GetNumberOfCells() == 4, "Missing tetrahedral surface");
    const auto field = [&](const char *name, int node, double reference)
    {
        auto *values = mesh->GetPointData()->GetArray(name);
        check(values && std::abs(values->GetTuple1(node) - reference) < 1e-12, name);
    };
    field("U3", 0, 0.);
    field("U3", 3, .1);
    field("E33", 0, .105);
    const double j = 1.1;
    const double mises = .5 * std::pow(j, -5. / 3) * (j * j - 1.);
    field("S_Mises", 3, mises);
    field("S33", 2, 4. * std::log(j) / j + 2 * mises / 3.);
    bool rejected = false;
    try
    {
        fea::readStep(result, "wrong-model-hash");
    }
    catch (const std::runtime_error &)
    {
        rejected = true;
    }
    check(rejected, "Mismatched model hash was accepted");

    AnalysisPage analysis;
    auto open = [&](int step, bool cached = false)
    {
        check(analysis.openIteration(root.path(), step), "Cannot open analysis");
        check(analysis.busy() != cached, "Unexpected finite element frame cache state");
        QElapsedTimer clock;
        clock.start();
        while (analysis.busy() && clock.elapsed() < 15000)
        {
            QCoreApplication::processEvents();
            QThread::msleep(10);
        }
        check(!analysis.busy() && analysis.viewport()->layerCount() == 1,
              analysis.findChild<QPlainTextEdit *>()->toPlainText());
    };
    open(1);
    auto *fields = analysis.findChild<QComboBox *>("analysisField");
    auto *table = analysis.findChild<QTableWidget *>();
    auto *solve = analysis.findChild<QPushButton *>("solve");
    auto *data = analysis.findChild<QPushButton *>("exportFields");
    check(!solve->isEnabled() && fields->count() == 18 && data->isEnabled(), "Incorrect standalone controls");
    check(fields->minimumSizeHint().width() > fields->fontMetrics().horizontalAdvance(fields->currentText()),
          "The selected result component must fit in the field chooser");
    table->setFixedWidth(250);
    analysis.resize(960, 900);
    analysis.show();
    QApplication::processEvents();
    check(table->columnCount() == 2 && table->horizontalScrollBar()->maximum() == 0 &&
              std::abs(table->columnWidth(0) - table->columnWidth(1)) <= 1,
          "The load table must fit both columns in a narrow pane");
    auto *details = table->item(0, 0);
    auto *value = table->cellWidget(0, 1)->findChild<QLineEdit *>();
    check(details->text().startsWith("load\nPressure\n") && details->toolTip().contains("surface") &&
              details->data(Qt::UserRole).toJsonObject()["name"] == "load" && value->isVisible() &&
              table->viewport()->rect().contains(QRect(value->mapTo(table->viewport(), QPoint()), value->size())) &&
              value->text().toDouble() == .04,
          "The load description or its parameter is clipped or missing");
    analysis.hide();
    QTemporaryDir frames;
    check(frames.isValid() && QFile::copy(model, folder + "/femodel_2.tfea") &&
              QFile::copy(result, folder + "/result_bend_iter_2.tres"),
          "Missing second animation frame");
    fields->setCurrentIndex(fields->findData("S_Mises"));
    open(2);
    open(1, true);
    check(fields->currentData() == "S_Mises", "Lost the selected field on a cache hit");
    auto *output = analysis.findChild<QPlainTextEdit *>("analysisOutput");
    output->appendPlainText("saved output path");
    analysis.setLanguage(false);
    check(output->toPlainText().contains("saved output path") && fields->currentData() == "S_Mises" &&
              fields->toolTip().contains("Shear strains") &&
              !table->cellWidget(0, 1)->findChild<QLineEdit *>()->accessibleName().isEmpty(),
          "Language change lost the analysis log, active field or field descriptions");
    analysis.showAnimationFrame(2, frames);
    check(analysis.viewport()->layerCount() == 1 && QFileInfo::exists(frames.filePath("0.vtp")) &&
              QDir(frames.path()).entryList({"*.csv"}, QDir::Files).isEmpty(),
          "Animated contours should only need the mesh");
    check(table->rowCount() == 1 && table->cellWidget(0, 1)->findChild<QLineEdit *>()->isReadOnly(),
          "Editable standalone loads");
    auto *exporter = analysis.findChild<AnalysisExport *>();
    exporter->writeTable(root.filePath("nodes.csv"));
    exporter->writeTable(root.filePath("nodes.npz"));
    check(QFileInfo(root.filePath("nodes.csv")).size() > 0 && QFileInfo(root.filePath("nodes.npz")).size() > 0,
          "Missing table export");
    check(!exporter->writeBundle(root.path(), "saved").isEmpty(), "No native model bundle");
    auto *location = exporter->findChild<QComboBox *>("exportLocation");
    for (const auto &name : QStringList{"reference_points", "elements"})
    {
        location->setCurrentIndex(location->findData(name));
        check(data->isEnabled(), "Missing field selection for " + name);
        QFile csv(root.filePath(name + ".csv"));
        exporter->writeTable(csv.fileName());
        check(csv.open(QIODevice::ReadOnly) && csv.readAll().count('\n') == 2, "Incorrect deferred table " + name);
    }
    // A resumed optimization may overwrite a result with the same name and size.
    QFile replaced(result);
    check(replaced.open(QIODevice::ReadWrite) &&
              replaced.setFileTime(QDateTime::currentDateTime().addSecs(-60), QFileDevice::FileModificationTime),
          "Cannot change result timestamp");
    replaced.close();
    bool stale = false;
    try
    {
        exporter->writeTable(root.filePath("stale.csv"));
    }
    catch (const std::runtime_error &)
    {
        stale = true;
    }
    check(stale && !QFileInfo::exists(root.filePath("stale.csv")), "Exported a frame after its source changed");
    open(2, true);
    open(1);
    auto *deformed = analysis.findChild<QCheckBox *>("analysisDeformed");
    check(!analysis.openIteration(root.path(), 99) && fields->count() == 0 && !fields->isEnabled() &&
              !deformed->isEnabled() && !data->isEnabled() && table->rowCount() == 0,
          "Missing iteration retained the previous contour controls or load parameters");
    analysis.clearResult();
    fixture(folder, true);
    check(QFile::remove(result), "Cannot prepare model-only test");
    open(1);
    check(!solve->isEnabled() && !fields->isEnabled() && !data->isEnabled() && table->rowCount() == 4,
          "Invalid unsolved case controls");
    const auto parameterNames = [&](const QString &load)
    {
        QStringList names;
        for (int row = 0; row < table->rowCount(); ++row)
        {
            if (table->item(row, 0)->data(Qt::UserRole).toJsonObject()["name"].toString() == load)
            {
                for (auto *edit : table->cellWidget(row, 1)->findChildren<QLineEdit *>())
                {
                    names << edit->accessibleName().section(" · ", 1);
                }
            }
        }
        return names;
    };
    const QStringList contact{
        "Repulsion distance scale f",        "Repulsion exponent f", "Normal alignment transition start g",
        "Normal alignment transition end g", "Cutoff distance h",    "Relative transition width h"};
    check(parameterNames("pair") == contact && parameterNames("self") == contact &&
              parameterNames("spring") == QStringList{"Spring stiffness k", "Anchor X coordinate",
                                                      "Anchor Y coordinate", "Anchor Z coordinate"},
          "Contact or inferred-length spring labels do not follow the saved parameter order");
    analysis.setLanguage(true);
    const QStringList translated{"罚函数距离尺度 f",   "罚函数指数 f", "法向对齐过渡起点 g",
                                 "法向对齐过渡终点 g", "罚函数阈值 h", "距离过渡相对宽度 h"};
    check(parameterNames("pair") == translated && parameterNames("self") == translated,
          "Contact parameter names did not follow the UI language");
}
