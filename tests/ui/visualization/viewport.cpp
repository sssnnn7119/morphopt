#include "visualization/scene.h"
#include "visualization/settings.h"
#include "visualization/viewport.h"
#include "postprocess/history_export.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QComboBox>
#include <QFile>
#include <QFontComboBox>
#include <QJsonDocument>
#include <QMouseEvent>
#include <QTreeWidget>
#include <QDoubleSpinBox>
#include <QSurfaceFormat>
#include <QTemporaryDir>
#include <QVTKOpenGLNativeWidget.h>
#include <vtkPointData.h>
#include <vtkCamera.h>
#include <vtkRenderWindow.h>
#include <vtkRenderer.h>
#include <vtkRendererCollection.h>

#include <cmath>
#include <stdexcept>

/// Exercise preview identities and saved layers without requiring a graphics context.
/// @param argv Bending task file followed by an optional run directory.
/// @return Zero when geometry, visibility, exports and deformation agree.
int main(int argc, char **argv)
{
    using namespace morphopt::ui;
    QSurfaceFormat::setDefaultFormat(QVTKOpenGLNativeWidget::defaultFormat());
    QApplication app(argc, argv);
    QTemporaryDir temp;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    app.setOrganizationName("MorphOptTest");
    app.setApplicationName("Viewport");
    const auto args = app.arguments();
    QFile source(args.value(1));
    if (!source.open(QIODevice::ReadOnly))
    {
        throw std::runtime_error("Expected a bending task");
    }
    const auto task = QJsonDocument::fromJson(source.readAll()).object();
    auto scene = definitionScene(task, ".", {}, "load_case_1");
    if (scene.layers.size() != 6 || !scene.cases.contains("load_case_2"))
    {
        throw std::runtime_error("Missing load layer");
    }
    const auto &exterior = scene.layers.at(0);
    if (exterior.name != "surface_0" || exterior.instance != "actuator-1" ||
        !exterior.cellNames.contains("surface_0_Head") || !exterior.cellNames.contains("surface_0_Bottom") ||
        !scene.layers.at(1).cellNames.isEmpty())
    {
        throw std::runtime_error("Incorrect fixed or free cap selections");
    }
    const auto bottom = faceMesh(exterior, "surface_0_Bottom");
    if (bottom->GetNumberOfCells() != 1 || std::abs(bottom->GetCenter()[2]) > 1e-5)
    {
        throw std::runtime_error("Incorrect bottom surface");
    }
    Viewport viewport;
    viewport.setLanguage(false);
    viewport.showDefinition(task, ".");
    const auto presets = viewport.findChild<QComboBox *>("viewportPreset");
    const auto list = viewport.findChild<QTreeWidget *>();
    const auto cases = viewport.findChild<QComboBox *>("viewportCases");
    const auto opacity = viewport.findChild<QDoubleSpinBox *>("viewportOpacity");
    if (!presets || !list || !cases || !opacity || cases->count() != 3 || viewport.layerCount() != 5)
    {
        throw std::runtime_error("Missing layer controls");
    }
    if (app.platformName() != "offscreen" && app.platformName() != "minimal")
    {
        viewport.resize(800, 600);
        viewport.show();
        app.processEvents();
        const QSize size(520, 420);
        if (viewport.screenshot().isNull() || viewport.screenshot(size, viewport.frameStyle()).size() != size)
        {
            throw std::runtime_error("No renderable scene");
        }
    }
    auto *mode = viewport.findChild<QComboBox *>("viewportMode");
    if (!mode || mode->currentIndex() != 1)
    {
        throw std::runtime_error("Expected assembly view");
    }
    mode->setCurrentIndex(0);
    if (viewport.layerCount() != 2 || cases->isVisibleTo(&viewport))
    {
        throw std::runtime_error("Part view did not hide the loads");
    }
    if (auto *canvas = viewport.findChild<QVTKOpenGLNativeWidget *>("vtkCanvas"))
    {
        auto *view = viewport.findChild<QComboBox *>("viewportView");
        view->activated(6);
        app.processEvents();
        auto *camera = canvas->renderWindow()->GetRenderers()->GetFirstRenderer()->GetActiveCamera();
        const auto center = QPointF(canvas->rect().center());
        const auto sendMouse = [](QWidget *target, QEvent::Type event, QPointF point)
        {
            QMouseEvent mouse(event, point, point, event == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                              event == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(target, &mouse);
        };
        sendMouse(canvas, QEvent::MouseButtonPress, center);
        sendMouse(canvas, QEvent::MouseButtonRelease, center);
        app.processEvents();
        if (!viewport.message().contains("surface_0_All, surface_0_Head"))
        {
            throw std::runtime_error(("Picking a cylinder cap failed: " + viewport.message()).toStdString());
        }
        for (auto *button : viewport.findChildren<QPushButton *>())
        {
            if (button->text().startsWith("Fly through"))
            {
                button->click();
                break;
            }
        }
        auto *flight = viewport.findChild<QDialog *>();
        auto *target = flight ? flight->findChild<QVTKOpenGLNativeWidget *>("vtkCanvas") : nullptr;
        if (!target)
        {
            throw std::runtime_error("No flight viewport");
        }
        auto *snapshot = target->renderWindow()->GetRenderers()->GetFirstRenderer()->GetActiveCamera();
        if (snapshot == camera || snapshot->GetParallelProjection() || !camera->GetParallelProjection())
        {
            throw std::runtime_error("Flight camera is not independent");
        }
        sendMouse(target, QEvent::MouseMove, center);
        if (std::abs(snapshot->GetDirectionOfProjection()[2] + 1.) > 1e-5)
        {
            throw std::runtime_error("Mouse movement before pressing rotated the flight camera");
        }
        sendMouse(target, QEvent::MouseButtonPress, center);
        sendMouse(target, QEvent::MouseMove, center + QPointF(30, -400));
        sendMouse(target, QEvent::MouseButtonRelease, center + QPointF(30, -400));
        if (std::abs(snapshot->GetDirectionOfProjection()[2]) > .9 ||
            std::abs(camera->GetDirectionOfProjection()[2] + 1.) > 1e-5)
        {
            throw std::runtime_error("Dragging failed to turn only the flight camera");
        }
        flight->close();
    }
    viewport.showPartSet("actuator", "surface", "surface_0_Head");
    if (!viewport.message().contains("Surface set: surface_0_Head"))
    {
        throw std::runtime_error("Missing cylinder cap in part view");
    }
    viewport.showPartSet("actuator", "nodes", "surface_0_Bottom");
    if (!viewport.message().contains("Node set: surface_0_Bottom"))
    {
        throw std::runtime_error("Missing cylinder cap nodes in the standalone part view");
    }
    mode->setCurrentIndex(1);
    presets->setCurrentIndex(1);
    if (list->topLevelItem(0)->checkState(0) != Qt::Checked || list->topLevelItem(1)->checkState(0) != Qt::Unchecked)
    {
        throw std::runtime_error("Isolating the exterior did not hide the cavity");
    }
    QFile fea(temp.filePath("fea.vtp"));
    if (!fea.open(QIODevice::WriteOnly))
    {
        throw std::runtime_error("Cannot create a finite element fixture");
    }
    fea.write(R"(<VTKFile type="PolyData" version="1.0" byte_order="LittleEndian"><PolyData>
        <Piece NumberOfPoints="3" NumberOfPolys="1">
            <PointData Scalars="Mises">
                <DataArray Name="U" type="Float64" NumberOfComponents="3" format="ascii">0 0 1 0 0 2 0 0 3</DataArray>
                <DataArray Name="Mises" type="Float64" format="ascii">2 4 6</DataArray>
            </PointData>
            <Points><DataArray type="Float64" NumberOfComponents="3" format="ascii">0 0 0 1 0 0 0 1 0</DataArray></Points>
            <Polys>
                <DataArray type="Int32" Name="connectivity" format="ascii">0 1 2</DataArray>
                <DataArray type="Int32" Name="offsets" format="ascii">3</DataArray>
            </Polys>
        </Piece></PolyData></VTKFile>)");
    fea.close();
    const auto field = meshScene(fea.fileName(), "Mises", 2.);
    if (field.layers.isEmpty() || field.layers.front().mesh->GetPoint(1)[2] != 4. ||
        !field.layers.front().mesh->GetPointData()->HasArray("Mises"))
    {
        throw std::runtime_error("Mesh deformation did not preserve the stress field");
    }
    const auto stl = temp.filePath("preview.stl");
    if (!viewport.exportMesh(stl) || meshScene(stl, {}).layers.isEmpty())
    {
        throw std::runtime_error("STL export failed");
    }
    presets->setCurrentIndex(0);

    if (list->topLevelItem(1)->checkState(0) != Qt::Checked || opacity->value() != .28)
    {
        throw std::runtime_error("The complete preset did not restore the cavity");
    }
    QDir().mkpath(temp.filePath("log/views"));
    QFile archive(temp.filePath("log/views/iteration_000001.vtm"));
    QFile density(temp.filePath("log/views/field.vti"));
    if (!archive.open(QIODevice::WriteOnly) || !density.open(QIODevice::WriteOnly))
    {
        throw std::runtime_error("Cannot create a material view");
    }
    archive.write(R"(<VTKFile type="vtkMultiBlockDataSet"><vtkMultiBlockDataSet>
        <Block name="Part"><Block name="shape">
            <DataSet name="surface_0" file="../../fea.vtp"/>
            <DataSet name="net_0" file="../../fea.vtp"/>
        </Block></Block>
        <Block name="Material"><Block name="density"><DataSet name="mesh_0" file="field.vti"/></Block></Block>
        </vtkMultiBlockDataSet></VTKFile>)");
    density.write(R"(<VTKFile type="ImageData" version="1.0" byte_order="LittleEndian">
        <ImageData WholeExtent="0 4 0 1 0 1" Origin="0 0 0" Spacing=".25 .5 .5">
        <FieldData><DataArray Name="density_max" type="Float64" NumberOfTuples="1" format="ascii">10</DataArray></FieldData>
        <Piece Extent="0 4 0 1 0 1"><PointData Scalars="density">
            <DataArray Name="density" type="Float64" format="ascii">
                0 2.5 5 7.5 10  0 2.5 5 7.5 10  0 2.5 5 7.5 10  0 2.5 5 7.5 10
            </DataArray>
        </PointData></Piece></ImageData></VTKFile>)");
    archive.close();
    density.close();
    for (const auto [limit, minimum] : {std::pair{0., 0.}, std::pair{.5, .25}, std::pair{.8, .75}})
    {
        const auto result = resultScene(temp.path(), 1, {}, 1., limit, "density");
        if (result.layers.size() != 1 || result.layers.front().mesh->GetBounds()[0] != minimum)
        {
            throw std::runtime_error("Incorrect relative density cutoff");
        }
    }
    viewport.setResultComponent("density");
    viewport.showResult(temp.path(), 1);
    auto *threshold = viewport.findChild<QDoubleSpinBox *>("densityThreshold");
    auto *colormap = viewport.findChild<QComboBox *>("layerColormap");
    auto *bar = viewport.findChild<QCheckBox *>("layerScalarBar");
    auto *edges = viewport.findChild<QCheckBox *>("layerEdges");
    auto *line = viewport.findChild<QDoubleSpinBox *>("layerLineWidth");
    if (!threshold || threshold->isHidden() || !colormap || !bar || !edges || !line)
    {
        throw std::runtime_error("Missing material controls");
    }
    threshold->setValue(.8);
    colormap->setCurrentText("gray");
    bar->setChecked(false);
    if (!viewport.hasContours() || viewport.frameStyle().legend)
    {
        throw std::runtime_error("Hiding a color bar must keep its contours available for export");
    }
    edges->setChecked(true);
    line->setValue(2.);
    opacity->setValue(.4);
    viewport.setResultComponent("shape");
    viewport.showResult(temp.path(), 1);
    if (viewport.hasContours() || !threshold->isHidden() || presets->itemData(1) != "surface:0" ||
        presets->itemData(2) != "surface:0:control-net")
    {
        throw std::runtime_error("Unexpected controls on surface view");
    }
    viewport.setResultComponent("density");
    viewport.showResult(temp.path(), 1);
    if (threshold->value() != .8 || colormap->currentData() != "gray" || bar->isChecked() || !edges->isChecked() ||
        line->value() != 2. || opacity->value() != .4)
    {
        throw std::runtime_error("Material settings lost after switching components");
    }
    viewport.findChild<QCheckBox *>("layerScalars")->setChecked(false);
    if (viewport.hasContours() || !colormap->isHidden() || !bar->isHidden())
    {
        throw std::runtime_error("Scalar controls remain visible without contours");
    }
    viewport.setResultComponent({});
    if (args.size() > 2)
    {
        viewport.showResult(args.at(2), 1);
        if (viewport.layerCount() != 6 || cases->count() != 3)
        {
            throw std::runtime_error("Missing design or control net");
        }
        opacity->setValue(.42);
        presets->setCurrentIndex(2);
        if (opacity->value() != 1. || list->topLevelItem(0)->checkState(0) != Qt::Checked ||
            list->topLevelItem(1)->checkState(0) != Qt::Unchecked ||
            list->topLevelItem(2)->checkState(0) != Qt::Checked)
        {
            throw std::runtime_error("Control net preset did not restore surface visibility and opacity");
        }
        viewport.showResult(args.at(2), 2);
        if (presets->currentIndex() != 2 || list->topLevelItem(2)->checkState(0) != Qt::Checked)
        {
            throw std::runtime_error("Lost control net during playback");
        }
        presets->setCurrentIndex(0);

        if (opacity->value() != .28 || list->topLevelItem(2)->checkState(0) != Qt::Unchecked)
        {
            throw std::runtime_error("Complete preset did not restore shell opacity");
        }
        cases->setCurrentIndex(1);

        if (viewport.layerCount() != 1)
        {
            throw std::runtime_error("Missing deformation");
        }
        viewport.showResult(args.at(2), 2);
        if (cases->currentIndex() != 1 || viewport.layerCount() != 1)
        {
            throw std::runtime_error("Changed load case while stepping through history");
        }
    }
    viewport.showAnalysis({{fea.fileName(), .5, true, true, false}, {fea.fileName(), 1., false, false, true}}, "Mises",
                          true);
    if (viewport.layerCount() != 2 || cases->isVisibleTo(&viewport) || !viewport.hasContours())
    {
        throw std::runtime_error("Expected two independent analyses");
    }
    {
        HistoryExport dialog(nullptr, &viewport, temp.path(), 1, 1, false, {}, true);
        auto *legend = dialog.findChild<QCheckBox *>("showColorBar");
        auto *font = dialog.findChild<QFontComboBox *>("colorBarFont");
        if (!legend->isEnabledTo(legend->parentWidget()) || !legend->isChecked() ||
            !font->isEnabledTo(font->parentWidget()))
        {
            throw std::runtime_error("Visible stress contours must enable color bar export");
        }
        legend->setChecked(false);
        if (font->isEnabledTo(font->parentWidget()) || !viewport.frameStyle().legend)
        {
            throw std::runtime_error("Export legend options changed the live view");
        }
    }
    if (viewport.isVisible())
    {
        const QSize size(520, 420);
        const auto original = viewport.frameStyle();
        const auto before = viewport.screenshot(size, original);
        auto style = original;
        style.transparent = true;
        style.axes = false;
        style.legend = false;
        const auto plain = viewport.screenshot(size, style);
        style.axes = true;
        const auto axes = viewport.screenshot(size, style);
        style.axes = false;
        style.legend = true;
        const auto legend = viewport.screenshot(size, style);
        style.legendFont.setPixelSize(28);
        const auto large = viewport.screenshot(size, style);
        const auto restored = viewport.frameStyle();
        if (plain.isNull() || !plain.hasAlphaChannel() || qAlpha(plain.pixel(0, 0)) != 0 ||
            qAlpha(before.pixel(0, 0)) != 255 || axes.copy(0, 320, 120, 100) == plain.copy(0, 320, 120, 100) ||
            legend.copy(180, 320, 320, 100) == plain.copy(180, 320, 320, 100) || large == legend ||
            restored.axes != original.axes || restored.legend != original.legend ||
            restored.legendFont != original.legendFont ||
            viewport.screenshot(size, restored).pixel(0, 0) != before.pixel(0, 0))
        {
            throw std::runtime_error("Frame overrides failed or changed the interactive viewport");
        }
    }
    bool applied = false;
    QTimer::singleShot(0,
                       [&]
                       {
                           auto *dialog = qobject_cast<QDialog *>(app.activeModalWidget());
                           if (!dialog)
                           {
                               app.exit(1);
                               return;
                           }
                           auto *buttons = dialog->findChild<QDialogButtonBox *>();
                           auto *projection = dialog->findChild<QComboBox *>("projection");
                           auto *ambient = dialog->findChild<QDoubleSpinBox *>("ambient");
                           auto *preview = dialog->findChild<Viewport *>();
                           if (buttons && projection && ambient && preview && preview->layerCount() == 2)
                           {
                               projection->setCurrentIndex(1);
                               ambient->setValue(.35);
                               const auto original = RenderSettings::read();
                               buttons->button(QDialogButtonBox::Apply)->click();
                               const auto saved = RenderSettings::read();
                               applied = dialog->isVisible() && original.parallel && original.ambient == .17 &&
                                         !saved.parallel && saved.ambient == .35;
                               ambient->setValue(.1);
                           }
                           dialog->reject();
                       });
    Viewport::editSettings(&viewport, false);
    if (!applied || RenderSettings::read().ambient != .35)
    {
        throw std::runtime_error("Applying and cancelling lighting preferences failed");
    }
    viewport.clear();
    if (viewport.layerCount())
    {
        throw std::runtime_error("Stale scene after clearing");
    }
}
