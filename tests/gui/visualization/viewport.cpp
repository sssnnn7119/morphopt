#include "application/editor_bindings.h"
#include "visualization/scene.h"
#include "visualization/settings.h"
#include "visualization/viewport.h"
#include "postprocess/history_export.h"

#include <QAction>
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
#include <QPointingDevice>
#include <QTouchEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QSlider>
#include <QEventLoop>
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

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

/// Exercise preview identities and saved layers without requiring a graphics context.
/// @param argv Bending task file followed by an optional run directory.
/// @return Zero when geometry, visibility, exports and deformation agree.
int main(int argc, char **argv)
{
    using namespace morphopt::gui;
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
    const auto loads = definition::section(task, "loads") + "/children";
    auto detached = task;
    const auto components = definition::get(task, loads).toArray();
    for (int i = 0; i < components.size(); ++i)
    {
        const auto type = components.at(i)["params"]["type"];
        const auto path = loads + "/" + QString::number(i) + "/params/";
        if (type == "Pressure" || type == "BoundaryCondition")
        {
            detached = definition::put(detached, path + (type == "Pressure" ? "surface_name" : "set_nodes_name"), "");
        }
    }
    if (definitionScene(detached, ".", {}, "load_case_1").layers.size() != scene.layers.size() - 2)
    {
        throw std::runtime_error("A missing load target must not highlight the entire part");
    }
    // Invalid targets must not acquire a phantom reference point at the origin.
    const auto extra = QJsonDocument::fromJson(R"([
        {"kind":"fea_component","name":"force","params":{"type":"ConcentratedForce","rp_name":"missing"}},
        {"kind":"fea_component","name":"body","params":{"type":"Bodyforce","instance_name":"missing"}},
        {"kind":"fea_component","name":"spring","params":{"type":"SpringToGround","rp_name":"RP_1"}},
        {"kind":"fea_component","name":"lock","params":{"type":"PenaltyDoF","obj_name":"actuator-1","obj_type":"instance"}},
        {"kind":"fea_component","name":"joint","params":{"type":"SphericalJoint","rp_name1":"RP_1","rp_name2":"RP_2"}}
    ])")
                           .array();
    auto augmented = components;
    for (const auto &value : extra)
    {
        augmented.append(value);
    }
    auto withJoint = definition::put(task, loads, augmented);
    withJoint = definition::put(withJoint, definition::section(task, "steps") + "/params/step_values/load_case_1",
                                QJsonObject{{"force", QJsonArray{1, 0, 0}},
                                            {"body", QJsonArray{0, 1, 0}},
                                            {"spring", QJsonArray{0, 0, 1, 2, 3}},
                                            {"lock", QJsonArray{10, 0}},
                                            {"joint", QJsonArray{5, 1, 2, 3}},
                                            {"pressure_1", QJsonArray{.06}}});
    const auto active = definitionScene(withJoint, ".", {}, "load_case_1");
    if (definitionScene(withJoint, ".", {}, {}).layers.size() != 5 || active.layers.size() != 8 ||
        active.layers.at(6).name != "lock" || std::abs(active.layers.at(6).mesh->GetCenter()[2] - 40.) > 1e-5 ||
        active.layers.last().name != "joint" || std::abs(active.layers.last().mesh->GetCenter()[2] - 3.) > 1e-5)
    {
        throw std::runtime_error("Joint, spring and penalty previews must respect the active case and target position");
    }
    const auto &exterior = scene.layers.at(0);
    if (exterior.name != "surface_0" || exterior.instance != "actuator-1" ||
        !exterior.cellNames.contains("surface_0_Head") || !exterior.cellNames.contains("surface_0_Bottom") ||
        !scene.layers.at(1).cellNames.isEmpty())
    {
        throw std::runtime_error("Incorrect fixed or free cap selections");
    }
    const auto &cavity = scene.layers.at(1).mesh;
    const auto *bounds = cavity->GetBounds();
    if (std::abs(bounds[4] - 3.) > 1e-5 || std::abs(bounds[5] - 77.) > 1e-5)
    {
        throw std::runtime_error("The preview must include both hemispheres in the specified length");
    }
    for (vtkIdType i = 0; i < cavity->GetNumberOfPoints(); ++i)
    {
        const auto *p = cavity->GetPoint(i);
        if (std::abs(std::hypot(p[0], p[1], p[2] - std::clamp(p[2], 7., 73.)) - 4.) > 1e-5)
        {
            throw std::runtime_error("The cavity preview must have hemispherical ends");
        }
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
        auto *labels = viewport.findChild<QAction *>("viewportLoadLabels");
        if (!labels)
        {
            throw std::runtime_error("Missing load label control");
        }
        // At a narrow aspect ratio the coupling card used to cross the right border.
        const QSize narrow(420, 510);
        const auto labelled = viewport.screenshot(narrow, viewport.frameStyle());
        labels->setChecked(false);
        const auto unlabelled = viewport.screenshot(narrow, viewport.frameStyle());
        labels->setChecked(true);
        const int w = narrow.width(), h = narrow.height();
        if (labelled.isNull() || unlabelled.isNull() || labelled == unlabelled ||
            labelled.copy(w - 4, 0, 4, h) != unlabelled.copy(w - 4, 0, 4, h) ||
            labelled.copy(0, 0, 4, h) != unlabelled.copy(0, 0, 4, h))
        {
            throw std::runtime_error("The annotation cards must leave a clear margin on narrow views");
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
        QString pickedName, pickedPart;
        int picks = 0;
        const auto pickConnection = QObject::connect(&viewport, &Viewport::facePicked,
                                                     [&](const QString &name, const QString &part)
                                                     {
                                                         ++picks;
                                                         pickedName = name;
                                                         pickedPart = part;
                                                     });
        sendMouse(canvas, QEvent::MouseButtonPress, center);
        sendMouse(canvas, QEvent::MouseButtonRelease, center);
        app.processEvents();
        if (!viewport.message().contains("surface_0_All, surface_0_Head") || pickedName != "surface_0_Head" ||
            pickedPart != "actuator")
        {
            throw std::runtime_error(("Picking a cylinder cap failed: " + viewport.message()).toStdString());
        }
        viewport.setLanguage(true);
        if (!viewport.message().contains("部件：actuator") || !viewport.message().contains("surface_0_Head"))
        {
            throw std::runtime_error("Language change lost the picked face or left its label untranslated");
        }
        viewport.setLanguage(false);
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
        const auto press = [target](int key)
        {
            QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier);
            QApplication::sendEvent(target, &event);
        };
        const auto tick = []
        {
            QEventLoop loop;
            QTimer::singleShot(80, &loop, &QEventLoop::quit);
            loop.exec();
        };
        app.processEvents();
        const auto height = snapshot->GetPosition()[2];
        const auto x = snapshot->GetPosition()[0];
        press(Qt::Key_W);
        tick();
        if (snapshot->GetPosition()[2] != height || snapshot->GetPosition()[0] == x)
        {
            throw std::runtime_error("W must move horizontally even when the flight camera looks up or down");
        }
        QEvent deactivate(QEvent::WindowDeactivate);
        QApplication::sendEvent(target, &deactivate);
        const auto stopped = snapshot->GetPosition()[0];
        tick();
        if (snapshot->GetPosition()[0] != stopped)
        {
            throw std::runtime_error("Deactivating the flight window left a movement key pressed");
        }
        press(Qt::Key_R);
        if (std::abs(snapshot->GetDirectionOfProjection()[2] + 1.) > 1e-5 || snapshot->GetPosition()[0] != x)
        {
            throw std::runtime_error("R did not restore the original flight pose");
        }
        press(Qt::Key_Escape);
        if (flight->isVisible())
        {
            throw std::runtime_error("Escape did not close the independent flight window");
        }
        sendMouse(canvas, QEvent::MouseButtonPress, QPointF(4, 4));
        sendMouse(canvas, QEvent::MouseButtonRelease, QPointF(4, 4));
        app.processEvents();
        if (!pickedName.isEmpty() || !pickedPart.isEmpty())
        {
            throw std::runtime_error("Picking the background did not clear both the face and the part");
        }

        QPointingDevice screen("Touchscreen", 101, QInputDevice::DeviceType::TouchScreen,
                               QPointingDevice::PointerType::Finger, QInputDevice::Capability::Position, 5, 0);
        const auto finger = [&](int id, QEventPoint::State state, QPointF offset)
        {
            const auto global = canvas->mapToGlobal(center + offset);
            return QEventPoint(id, state, canvas->window()->mapFromGlobal(global), global);
        };
        const auto touch = [&](QEvent::Type type, const QList<QEventPoint> &points)
        {
            QTouchEvent event(type, &screen, Qt::NoModifier, points);
            QApplication::sendEvent(canvas, &event);
            app.processEvents();
        };
        picks = 0;
        touch(QEvent::TouchBegin, {finger(1, QEventPoint::Pressed, {})});
        touch(QEvent::TouchEnd, {finger(1, QEventPoint::Released, {})});
        if (!canvas->testAttribute(Qt::WA_AcceptTouchEvents) || picks != 1 || pickedName != "surface_0_Head" ||
            pickedPart != "actuator")
        {
            throw std::runtime_error("A tap must pick the same cap as a mouse click exactly once");
        }
        touch(QEvent::TouchBegin, {finger(2, QEventPoint::Pressed, {-65, 0})});
        touch(QEvent::TouchUpdate, {finger(2, QEventPoint::Updated, {35, 25})});
        touch(QEvent::TouchEnd, {finger(2, QEventPoint::Released, {35, 25})});
        if (picks != 1 || std::abs(camera->GetDirectionOfProjection()[2] + 1.) < 1e-5)
        {
            throw std::runtime_error("Dragging one finger must orbit without picking");
        }

        view->activated(6);
        const auto scale = camera->GetParallelScale();
        const auto focalY = camera->GetFocalPoint()[1];
        touch(QEvent::TouchBegin, {finger(3, QEventPoint::Pressed, {-40, 0})});
        touch(QEvent::TouchUpdate,
              {finger(3, QEventPoint::Stationary, {-40, 0}), finger(4, QEventPoint::Pressed, {40, 0})});
        touch(QEvent::TouchUpdate,
              {finger(3, QEventPoint::Updated, {-80, 35}), finger(4, QEventPoint::Updated, {80, 35})});
        if (camera->GetParallelScale() >= scale || std::abs(camera->GetFocalPoint()[1] - focalY) < 1e-5)
        {
            throw std::runtime_error("A moving pinch must zoom and pan together");
        }
        const auto pose = [camera]
        {
            const auto *eye = camera->GetPosition();
            return std::array{eye[0], eye[1], eye[2], camera->GetParallelScale()};
        };
        const auto pinched = pose();
        touch(QEvent::TouchUpdate,
              {finger(3, QEventPoint::Released, {-80, 35}), finger(4, QEventPoint::Stationary, {80, 35})});
        touch(QEvent::TouchCancel, {});
        touch(QEvent::TouchBegin, {finger(5, QEventPoint::Pressed, {-90, -45})});
        touch(QEvent::TouchCancel, {});
        QObject::disconnect(pickConnection);
        if (picks != 1 || pose() != pinched)
        {
            throw std::runtime_error("Changing fingers or cancelling a gesture must not move the camera or pick");
        }
        view->activated(6);
    }
    viewport.showPartSet("actuator", "surface", "surface_0_Head");
    if (!viewport.message().contains("Surface set: surface_0_Head"))
    {
        throw std::runtime_error("Missing cylinder cap in part view");
    }
    viewport.showPartSet("actuator", "nodes", "surface_0_Bottom");
    if (!viewport.message().contains("Node set: surface_0_Bottom"))
    {
        throw std::runtime_error(("Missing cylinder cap nodes: " + viewport.message()).toStdString());
    }
    auto *section = viewport.findChild<QCheckBox *>("viewportSection");
    auto *position = viewport.findChild<QSlider *>("viewportSectionPosition");
    auto *axis = viewport.findChild<QComboBox *>("viewportAxis");
    auto *reverse = viewport.findChild<QCheckBox *>("viewportSectionReverse");
    auto *coordinate = viewport.findChild<QLabel *>("viewportSectionCoordinate");
    if (!section || !position || !axis || !reverse || !coordinate || axis->isEnabled() || position->isEnabled() ||
        reverse->isEnabled() || !coordinate->text().isEmpty())
    {
        throw std::runtime_error("Section controls must be inactive before enabling the clipping plane");
    }
    section->setChecked(true);
    axis->setCurrentIndex(2);
    position->setValue(250);
    reverse->setChecked(true);
    viewport.setLanguage(true);
    viewport.showDefinition(task, ".");
    if (!axis->isEnabled() || !position->isEnabled() || !reverse->isChecked() || coordinate->text() != "Z = 20" ||
        !viewport.message().contains("节点集：surface_0_Bottom"))
    {
        throw std::runtime_error("Clipping, translating and refreshing must retain the named node selection");
    }
    viewport.setLanguage(false);
    section->setChecked(false);
    if (!coordinate->text().isEmpty() || !viewport.message().contains("Node set: surface_0_Bottom"))
    {
        throw std::runtime_error("Turning off clipping should only clear the plane coordinate");
    }
    mode->setCurrentIndex(1);
    if (viewport.message().contains("surface_0_Bottom"))
    {
        throw std::runtime_error("Local node selection leaked into assembly view");
    }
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
        </Block><Block name="other">
            <DataSet name="surface_0" file="../../fea.vtp"/>
            <DataSet name="net_0" file="../../fea.vtp"/>
        </Block></Block>
        <Block name="Material">
            <Block name="density"><DataSet name="mesh_0" file="field.vti"/></Block>
            <Block name="infill"><DataSet name="mesh_0" file="field.vti"/></Block>
        </Block>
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
    if (!QFile::copy(archive.fileName(), temp.filePath("log/views/iteration_000002.vtm")))
    {
        throw std::runtime_error("Cannot prepare the second design frame");
    }
    for (const auto [limit, minimum] : {std::pair{0., 0.}, std::pair{.5, .25}, std::pair{.8, .75}})
    {
        const auto result = resultScene(temp.path(), 1, {}, 1., {{"density", limit}});
        if (result.layers.size() != 6 || result.layers.at(4).mesh->GetBounds()[0] != minimum ||
            result.layers.at(5).mesh->GetBounds()[0] != .25)
        {
            throw std::runtime_error("Incorrect relative density cutoff");
        }
    }
    viewport.showResult(temp.path(), 1);
    const auto checked = [&]
    {
        QList<int> rows;
        for (int row = 0; row < list->topLevelItemCount(); ++row)
        {
            if (list->topLevelItem(row)->checkState(0) == Qt::Checked)
            {
                rows.append(row);
            }
        }
        return rows;
    };
    if (presets->currentText() != "All components-Overview" || list->topLevelItemCount() != 8 ||
        checked() != QList<int>{0, 3, 6, 7} || list->topLevelItem(0)->text(0) != "shape-Surface 0" ||
        list->topLevelItem(3)->text(0) != "other-Surface 0" || presets->findText("shape-All surfaces") < 0)
    {
        throw std::runtime_error("The design overview should show every component and label its layers");
    }
    presets->setCurrentIndex(presets->findText("other-Surface 0 (control net)"));
    if (checked() != QList<int>{3, 5} || viewport.hasContours() ||
        viewport.selectedComponentPath() != QStringList{"Part", "other"})
    {
        throw std::runtime_error("A control net preset matched another part with the same surface number");
    }
    viewport.setLanguage(true);
    if (presets->currentText() != "other-曲面 0（控制点网格）" || checked() != QList<int>{3, 5})
    {
        throw std::runtime_error("Changing the UI language lost the selected component preset");
    }
    viewport.setLanguage(false);
    presets->setCurrentIndex(presets->findText("density-Density field"));
    if (checked() != QList<int>{6} || viewport.selectedComponentPath() != QStringList{"Material", "density"})
    {
        throw std::runtime_error("A material preset must select only that density field");
    }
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
    list->topLevelItem(5)->setCheckState(0, Qt::Checked);
    list->setCurrentItem(list->topLevelItem(7));
    if (threshold->value() != .5 || colormap->currentData() != "viridis" || !bar->isChecked())
    {
        throw std::runtime_error("A material inherited the other material's display settings");
    }
    threshold->setValue(.2);
    viewport.showResult(temp.path(), 2);
    if (presets->currentData() != "custom" || viewport.selectedComponentPath() != QStringList{"Material", "infill"} ||
        threshold->value() != .2 ||
        checked() != QList<int>{5, 6})
    {
        throw std::runtime_error("The mixed design selection did not survive playback");
    }
    list->setCurrentItem(list->topLevelItem(6));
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
