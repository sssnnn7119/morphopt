#include "application/kernel.h"
#include "postprocess/component_export.h"
#include "postprocess/results_page.h"
#include "widgets/analysis_export.h"
#include "widgets/analysis_page.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QTimer>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QTableWidget>
#include <QThread>
#include <QTreeWidget>

#include <vtkDoubleArray.h>
#include <vtkImageData.h>
#include <vtkPointData.h>
#include <vtkXMLImageDataReader.h>
#include <vtkXMLImageDataWriter.h>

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

    /// Export the updated SIMP controls, using the original image only for its grid and full-density scale.
    void checkMaterial(const QString &root)
    {
        vtkNew<vtkImageData> grid;
        grid->SetDimensions(41, 5, 5);
        grid->SetSpacing(2, 2, 2);
        vtkNew<vtkDoubleArray> full;
        full->SetName("density_max");
        full->InsertNextValue(1.);
        grid->GetFieldData()->AddArray(full);
        vtkNew<vtkDoubleArray> initial;
        initial->SetName("density");
        initial->SetNumberOfValues(grid->GetNumberOfPoints());
        initial->FillValue(1.);
        grid->GetPointData()->SetScalars(initial);
        const auto view = root + "/source.vti";
        vtkNew<vtkXMLImageDataWriter> writer;
        writer->SetFileName(view.toUtf8().constData());
        writer->SetInputData(grid);
        check(writer->Write(), view);
        const auto run = [](const QStringList &args)
        {
            QProcess process;
            process.start(desktopExecutable(), QStringList{"--worker"} + args);
            check(process.waitForFinished(30000) && process.exitCode() == 0, "Sampling command failed");
        };
        ComponentExport material{root, 2, {{"name", "body"}, {"mesh_0", view}}, {}};
        const auto target = root + "/body";
        material.write(target, run);
        vtkNew<vtkXMLImageDataReader> output;
        output->SetFileName((target + "/density.vti").toUtf8().constData());
        output->Update();
        auto values = output->GetOutput()->GetPointData()->GetScalars();
        check(values && values->GetNumberOfTuples() == grid->GetNumberOfPoints(), "Missing density grid");
        for (const auto &[i, logit] : {std::pair<vtkIdType, double>{0, 2.}, {grid->GetNumberOfPoints() - 1, .4}})
        {
            double ratio = 1. / (1. + std::exp(-logit));
            double expected = .01 + .99 * ratio / (1 + 3 * (1 - ratio));
            check(std::abs(values->GetTuple1(i) - expected) < 1e-12, "Incorrect SIMP material interpolation");
        }
        material.voxelSize = 2;
        material.threshold = .7;
        material.write(target, run);
    }

    /// Keep a private analysis and archived results separate while the observer changes iterations.
    void checkAnalysis(const QString &root)
    {
        ResultsPage page;
        auto analysis = new AnalysisPage;
        page.setAnalysisPage(analysis);
        QObject::connect(&page, &ResultsPage::analysisRequested, analysis, &AnalysisPage::openIteration);
        check(page.openDirectory(root), "No optimization history");
        page.showCases();
        auto wait = [&]
        {
            QElapsedTimer clock;
            clock.start();
            while (analysis->busy() && clock.elapsed() < 30000)
            {
                QCoreApplication::processEvents();
                QThread::msleep(10);
            }
            check(!analysis->busy() && analysis->viewport()->layerCount() > 0,
                  analysis->findChild<QPlainTextEdit *>()->toPlainText());
        };
        wait();
        auto slider = page.findChild<QSlider *>("historySlider");
        auto follow = page.findChild<QCheckBox *>("followLatest");
        auto tree = analysis->findChild<QTreeWidget *>("analysisCases");
        auto fields = analysis->findChild<QComboBox *>("analysisField");
        auto table = analysis->findChild<QTableWidget *>();
        auto data = analysis->findChild<QPushButton *>("exportFields");
        auto native = analysis->findChild<QPushButton *>("exportNative");
        auto solve = analysis->findChild<QPushButton *>("solve");
        check(tree->topLevelItemCount() == 2 && slider->value() == 2, "Sparse case list was lost");
        tree->setCurrentItem(tree->topLevelItem(1));
        wait();
        check(!tree->currentItem()->checkState(0), "Selecting an editable case changed visibility");
        fields->setCurrentIndex(fields->findData("S_Mises"));
        auto editor = table->cellWidget(0, 1)->findChild<QLineEdit *>();
        editor->setText("0.02");
        editor->textEdited("0.02");
        check(!fields->isEnabled() && !data->isEnabled() && native->isEnabled(), "Stale data after load edit");
        analysis->setLanguage(false);
        check(table->cellWidget(0, 1)->findChild<QLineEdit *>()->text() == "0.02", "Language change lost edits");
        solve->click();
        check(analysis->pinned() && !slider->isEnabled() && !follow->isChecked() && !page.reset(),
              "Independent solve did not pin its model");
        wait();
        check(tree->topLevelItemCount() == 3 && tree->currentItem() == tree->topLevelItem(2) &&
                  fields->currentData() == "S_Mises",
              "Missing independent result");
        auto exports = analysis->findChild<AnalysisExport *>();
        QTimer::singleShot(0, analysis,
                           [root]
                           {
                               auto picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                               if (!picker)
                               {
                                   qFatal("Missing field export dialog");
                               }
                               picker->selectNameFilter(picker->nameFilters().last());
                               picker->selectFile(root + "/displacements.npz");
                               static_cast<QDialog *>(picker)->accept();
                           });
        data->click();
        check(analysis->pinned() && !slider->isEnabled(), "Pending table export was not pinned");
        wait();
        check(QFile::exists(root + "/displacements.npz"), "Background field export did not finish");
        check(!exports->writeBundle(root, "iteration").isEmpty(), "No native model bundle");
        slider->setValue(1);
        wait();
        check(tree->topLevelItemCount() == 2, "Private solution leaked into a different iteration");
        slider->setValue(2);
        wait();
        check(tree->topLevelItemCount() == 3, "Returning to the iteration lost its private solution");
        tree->setCurrentItem(tree->topLevelItem(2));
        check(fields->isEnabled() && data->isEnabled() && native->isEnabled(), "Private fields were not restored");
        check(analysis->openIteration(root, 3), "An unsolved model must still supply its default loads");
        wait();
        check(tree->topLevelItemCount() == 1 && tree->currentItem()->text(0) == "Saved model loads" &&
                  !fields->isEnabled() && !data->isEnabled() && native->isEnabled() && solve->isEnabled() &&
                  table->cellWidget(0, 1)->findChild<QLineEdit *>()->text().toDouble() == .04,
              "Unsolved models must display editable saved loads without offering solved fields");
        solve->click();
        wait();
        check(tree->topLevelItemCount() == 2 && fields->isEnabled() && data->isEnabled(),
              "Cannot solve saved loads without a saved equilibrium");
        check(page.reset() && page.directory().isEmpty() && tree->topLevelItemCount() == 0,
              "Clearing an idle result failed");
    }
}

int main(int argc, char **argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    check(argc == 2, "Expected path to the result archive");
    const QString root = app.arguments().at(1);
    checkMaterial(root);
    checkAnalysis(root);
}
