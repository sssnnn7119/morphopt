#include "viewport.h"

#include "scene.h"
#include "cad.h"
#include "camera_gestures.h"
#include "settings.h"
#include "application/kernel.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QCache>
#include <QCheckBox>
#include <QColorDialog>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include "widgets/file_dialogs.h"
#include <QFileInfo>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QTreeWidget>
#include <QPainter>
#include <QPainterPath>
#include <QElapsedTimer>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QSlider>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector3D>
#include <QVTKInteractor.h>
#include <QVTKOpenGLNativeWidget.h>

#include <vtkActor.h>
#include <vtkAppendPolyData.h>
#include <vtkAxesActor.h>
#include <vtkCamera.h>
#include <vtkCaptionActor2D.h>
#include <vtkCellData.h>
#include <vtkCellPicker.h>
#include <vtkCellArray.h>
#include <vtkCoordinate.h>
#include <vtkCylinderSource.h>
#include <vtkCubeAxesActor.h>
#include <vtkOutlineSource.h>
#include <vtkStringArray.h>
#include <vtkGenericOpenGLRenderWindow.h>
#include <vtkInteractorStyleTrackballCamera.h>
#include <vtkLookupTable.h>
#include <vtkLightKit.h>
#include <vtkPolyDataNormals.h>
#include <vtkMatrix4x4.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkOBJWriter.h>
#include <vtkOrientationMarkerWidget.h>
#include <vtkPlane.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyDataMapper.h>
#include <vtkProperty.h>
#include <vtkRenderer.h>
#include <vtkWindowToImageFilter.h>
#include <vtkScalarBarActor.h>
#include <vtkSphereSource.h>
#include <vtkTransform.h>
#include <vtkTransformFilter.h>
#include <vtkSTLWriter.h>
#include <vtkFieldData.h>
#include <vtkTextProperty.h>
#include <vtkTriangleFilter.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <functional>
#include <numbers>

namespace morphopt::gui
{
    namespace
    {
        /// Draw annotation cards at projected model coordinates with the system's CJK font.
        struct Overlay final : QWidget
        {
            std::function<void(QPainter &, QSize)> draw;
            explicit Overlay(QWidget *parent) : QWidget(parent)
            {
                setAttribute(Qt::WA_TransparentForMouseEvents);
                setAttribute(Qt::WA_NoSystemBackground);
                setAttribute(Qt::WA_TranslucentBackground);
            }
            void updateOverlay() { update(); }
            void paintEvent(QPaintEvent *) override
            {
                QPainter painter(this);
                draw(painter, size());
            }
        };

        // All coordinates are in the painter's logical pixels. Scan the free intervals on
        // both sides of the projected model, preferring the one nearest the anchor.
        QRectF placeLabel(const QRectF &frame, const QSizeF &size, QPointF anchor, double xmin, double xmax,
                          bool preferLeft, QList<QRectF> &occupied)
        {
            constexpr double gap = 6.;
            const double desired = anchor.y() - size.height() / 2.;
            QRectF best;
            double score = std::numeric_limits<double>::infinity();
            for (bool left : {preferLeft, !preferLeft})
            {
                const double x = std::clamp(left ? xmin - 2 * gap - size.width() : xmax + 2 * gap, frame.left(),
                                            frame.right() - size.width());
                double top = frame.top();
                const auto trySpace = [&](double bottom)
                {
                    if (bottom - top < size.height())
                    {
                        return;
                    }
                    const double y = std::clamp(desired, top, bottom - size.height());
                    const double cost = std::abs(y - desired) + (left == preferLeft ? 0. : size.height());
                    if (cost < score)
                    {
                        score = cost;
                        best = QRectF(QPointF(x, y), size);
                    }
                };
                for (const auto &box : std::as_const(occupied))
                {
                    if (box.right() + gap <= x || box.left() >= x + size.width() + gap)
                    {
                        continue;
                    }
                    trySpace(box.top() - gap);
                    top = std::max(top, box.bottom() + gap);
                }
                trySpace(frame.bottom());
            }
            if (best.isValid())
            {
                occupied.insert(std::lower_bound(occupied.begin(), occupied.end(), best,
                                                 [](const QRectF &a, const QRectF &b) { return a.top() < b.top(); }),
                                best);
            }
            return best;
        }

        struct Style
        {
            QColor color;
            double opacity;
            bool visible;
            bool edges = false;
            bool wireframe = false;
            bool lighting = true;
            bool scalars = true;
            bool scalarBar = true;
            double width = 1.;
            double pointSize = 4.5;
            QString colormap = "viridis";
        };

        struct Item
        {
            Layer layer;
            Style style;
            vtkSmartPointer<vtkActor> actor;
            vtkSmartPointer<vtkActor> accent;
            vtkSmartPointer<vtkLookupTable> colors;
        };

        QString key(const Layer &layer)
        {
            return layer.part + "/" + layer.instance + "/" + layer.name;
        }

        QString netKey(const Layer &surface)
        {
            if (surface.kind != LayerKind::Surface || !surface.name.startsWith("surface_"))
            {
                return {};
            }
            return surface.part + "/" + surface.instance + "/net_" + surface.name.sliced(8);
        }

        QString instanceName(const Layer &layer)
        {
            return layer.instance.isEmpty() ? layer.part : layer.instance;
        }

        QString layerTitle(const Layer &layer)
        {
            const auto owner = instanceName(layer);
            return owner.isEmpty() || owner == layer.name ? layer.name : owner + " · " + layer.name;
        }

        QComboBox *combo(const QString &name)
        {
            auto *box = new QComboBox;
            box->setObjectName(name);
            return box;
        }

        vtkSmartPointer<vtkActor> actorFor(vtkPolyData *mesh)
        {
            vtkNew<vtkPolyDataMapper> mapper;
            if (mesh->GetNumberOfPolys() > 0 && !mesh->GetPointData()->GetNormals())
            {
                vtkNew<vtkPolyDataNormals> normals;
                normals->SetInputData(mesh);
                normals->SplittingOff();
                normals->ConsistencyOff();
                mapper->SetInputConnection(normals->GetOutputPort());
            }
            else
            {
                mapper->SetInputData(mesh);
            }
            mapper->ScalarVisibilityOff();
            auto actor = vtkSmartPointer<vtkActor>::New();
            actor->SetMapper(mapper);
            return actor;
        }
    }

    struct Viewport::State
    {
        enum class Mode
        {
            Empty,
            Definition,
            Result,
            Mesh
        };
        Viewport *q;
        Mode mode = Mode::Empty;
        bool chinese = true;
        bool rebuilding = false;
        bool pendingFit = false;
        bool snapshot = false;
        bool asset = false;
        struct Selection
        {
            QString part;
            QString name;
            QString instance;
            QString setKind;
            QString failure;
        } selection;
        RenderSettings preferences;
        QByteArray setRequest;
        QJsonObject setMesh;
        unsigned long cameraObserver = 0;
        QTimer movement;
        QElapsedTimer clock;
        QSet<int> pressed;
        QVTKOpenGLNativeWidget *canvas = nullptr;
        vtkNew<vtkRenderer> renderer;
        vtkNew<vtkPlane> section;
        vtkNew<vtkOrientationMarkerWidget> axes;
        vtkNew<vtkAxesActor> marker;
        vtkNew<vtkScalarBarActor> scalarBar;
        vtkNew<vtkLookupTable> lookup;
        vtkSmartPointer<vtkActor> highlight;
        QList<Item> items;
        double bounds[6] = {};
        QPointF press;
        Qt::MouseButton pressedButton = Qt::NoButton;
        bool dragged = false;
        QJsonObject document;
        QString directory;
        QString field;
        QMap<QString, double> thresholds;
        // VTK reports the in-memory size of each archived mesh in KiB.
        QCache<QString, Scene> frames{5 * 1024 * 1024};
        QList<AnalysisModel> analysisModels;
        QPointer<QDialog> flight;
        QPointer<QPushButton> flightReset;
        Overlay *overlay = nullptr;
        QWidget *cameraRow = new QWidget;
        QWidget *definitionRow = new QWidget;
        QWidget *sectionRow = new QWidget;
        QLabel *viewLabel = new QLabel;
        QLabel *stepLabel = new QLabel;
        QLabel *partLabel = new QLabel;
        QLabel *coordinate = new QLabel;
        QComboBox *modeCombo = combo("viewportMode");
        double fieldScale = 1.;
        QString error;
        int iteration = 0;
        QMap<QString, Layer> previews;
        QMap<QString, QByteArray> requests;
        QMap<QString, QByteArray> cachedRequests;
        QPointer<QProcess> worker;
        std::unique_ptr<QTemporaryDir> scratch;
        QComboBox *parts = combo("viewportParts");
        QComboBox *cases = combo("viewportCases");
        QComboBox *preset = combo("viewportPreset");
        QComboBox *view = combo("viewportView");
        QComboBox *axis = combo("viewportAxis");
        QCheckBox *clip = new QCheckBox;
        QCheckBox *reverse = new QCheckBox;
        QSlider *position = new QSlider(Qt::Horizontal);
        QPushButton *fit = new QPushButton;
        QPushButton *flightButton = new QPushButton;
        QDoubleSpinBox *scale = new QDoubleSpinBox;
        QDoubleSpinBox *threshold = new QDoubleSpinBox;
        QLabel *info = new QLabel;
        QWidget *panel;
        QWidget *appearance = new QWidget;
        QFormLayout *form = new QFormLayout(appearance);
        QTreeWidget *list = new QTreeWidget;
        QPushButton *color = new QPushButton;
        QDoubleSpinBox *opacity = new QDoubleSpinBox;
        QDoubleSpinBox *lineWidth = new QDoubleSpinBox;
        QDoubleSpinBox *pointSize = new QDoubleSpinBox;
        QCheckBox *lighting = new QCheckBox;
        QCheckBox *edges = new QCheckBox;
        QCheckBox *scalars = new QCheckBox;
        QCheckBox *scalarVisible = new QCheckBox;
        QComboBox *colormap = new QComboBox;
        QAction *parallel;
        QAction *showLayers;
        QAction *fly;
        QAction *markers;
        QAction *labels;
        QAction *imageExport;
        QAction *rotate;
        QAction *background;
        QAction *surfaceExport;

        QString tr(const char *zh, const char *en) const { return QString::fromUtf8(chinese ? zh : en); }

        explicit State(Viewport *parent) : q(parent), panel(new QWidget(q))
        {
            auto *layout = new QVBoxLayout(q);
            layout->setContentsMargins(0, 0, 0, 0);
            auto row = [](QWidget *widget)
            {
                auto *bar = new QHBoxLayout(widget);
                bar->setContentsMargins(0, 0, 0, 0);
                return bar;
            };
            layout->addWidget(definitionRow);
            auto *top = row(definitionRow);
            modeCombo->addItems({"Part", "Assembly"});
            modeCombo->setCurrentIndex(1);
            top->addWidget(viewLabel);
            top->addWidget(modeCombo);
            top->addWidget(partLabel);
            top->addWidget(parts);
            top->addWidget(stepLabel);
            top->addWidget(cases);
            view->setSizeAdjustPolicy(QComboBox::AdjustToContents);
            modeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
            top->addStretch();
            layout->addWidget(sectionRow);
            auto *sectionLayout = row(sectionRow);
            sectionLayout->addWidget(clip);
            sectionLayout->addWidget(axis);
            sectionLayout->addWidget(position, 1);
            sectionLayout->addWidget(reverse);
            sectionLayout->addWidget(coordinate);
            axis->addItems({"X", "Y", "Z"});
            definitionRow->hide();
            sectionRow->hide();
            info->hide();
            auto *host = new QWidget;
            layout->addWidget(host, 1);
            auto *sceneLayout = new QVBoxLayout(host);
            sceneLayout->setContentsMargins(0, 0, 0, 0);
            sceneLayout->setSpacing(0);
            sceneLayout->addWidget(cameraRow);
            auto *toolbar = row(cameraRow);
            toolbar->addWidget(view);
            toolbar->addStretch();
            toolbar->addWidget(flightButton);
            toolbar->addWidget(fit);
            position->setObjectName("viewportSectionPosition");
            clip->setObjectName("viewportSection");
            reverse->setObjectName("viewportSectionReverse");
            coordinate->setObjectName("viewportSectionCoordinate");
            position->setRange(0, 1000);
            position->setValue(500);
            scale->setRange(-1000., 1000.);
            scale->setSingleStep(.1);
            scale->setValue(1.);
            scale->setPrefix("× ");
            scale->setKeyboardTracking(false);
            scale->setParent(q);
            scale->hide();
            threshold->setRange(0., 1.);
            threshold->setSingleStep(.05);
            threshold->setDecimals(3);
            threshold->setValue(.5);
            threshold->setKeyboardTracking(false);
            auto *menu = new QMenu(q);
            q->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(q, &QWidget::customContextMenuRequested, q,
                    [this, menu](const QPoint &p) { menu->exec(q->mapToGlobal(p)); });
            showLayers = menu->addAction(QString{});
            connect(showLayers, &QAction::triggered, q,
                    [this]
                    {
                        if (panel->parentWidget() != q)
                        {
                            panel->setFocus();
                            return;
                        }
                        QDialog dialog(q);
                        dialog.setWindowTitle(tr("图层", "Layers"));
                        auto *layout = new QVBoxLayout(&dialog);
                        layout->addWidget(panel);
                        panel->show();
                        dialog.resize(320, 410);
                        dialog.exec();
                        panel->setParent(q);
                    });
            auto toggle = [&](bool enabled)
            {
                auto *action = menu->addAction(QString{});
                action->setCheckable(true);
                action->setChecked(enabled);
                return action;
            };
            parallel = toggle(true);
            fly = toggle(false);
            fly->setObjectName("viewportFly");
            markers = toggle(true);
            labels = toggle(true);
            labels->setObjectName("viewportLoadLabels");
            rotate = menu->addAction(QString{});
            background = menu->addAction(QString{});
            menu->addSeparator();
            imageExport = menu->addAction(QString{});
            surfaceExport = menu->addAction(QString{});

            renderer->SetUseDepthPeeling(false);
#if VTK_VERSION_NUMBER >= VTK_VERSION_CHECK(9, 5, 0)
            renderer->SetUseOIT(true);
#endif
            const auto platform = QGuiApplication::platformName();
            if (platform != "offscreen" && platform != "minimal")
            {
                canvas = new QVTKOpenGLNativeWidget(q);
                canvas->setObjectName("vtkCanvas");
                canvas->setMinimumSize(120, 120);
                canvas->setFocusPolicy(Qt::StrongFocus);
                vtkNew<vtkGenericOpenGLRenderWindow> window;
                window->SetAlphaBitPlanes(1);
                window->SetMultiSamples(0);
                window->AddRenderer(renderer);
                canvas->setRenderWindow(window);
                vtkNew<vtkInteractorStyleTrackballCamera> interaction;
                canvas->interactor()->SetInteractorStyle(interaction);
                auto *gestures = new CameraGestures(canvas, renderer->GetActiveCamera());
                connect(fly, &QAction::toggled, gestures, &CameraGestures::setFlight);
                connect(gestures, &CameraGestures::changed, q,
                        [this]
                        {
                            renderer->ResetCameraClippingRange();
                            render();
                        });
                connect(gestures, &CameraGestures::tapped, q,
                        [this](QPointF point)
                        {
                            if (!fly->isChecked() && mode == Mode::Definition)
                            {
                                pick(point);
                            }
                        });
                connect(gestures, &CameraGestures::doubleTapped, q,
                        [this]
                        {
                            if (flightReset)
                            {
                                flightReset->click();
                            }
                            else
                            {
                                fitCamera();
                            }
                        });
                connect(gestures, &CameraGestures::held, q,
                        [this, menu](QPointF point) { menu->popup(canvas->mapToGlobal(point.toPoint())); });
                axes->SetOrientationMarker(marker);
                axes->SetDefaultRenderer(renderer);
                axes->SetInteractor(canvas->interactor());
                marker->SetXAxisLabelText("X");
                marker->SetYAxisLabelText("Y");
                marker->SetZAxisLabelText("Z");
                marker->SetConeRadius(.4);
                marker->SetNormalizedShaftLength(.8, .8, .8);
                marker->SetNormalizedTipLength(.2, .2, .2);
                sizeAxisLabels(1);
                axes->EnabledOn();
                axes->InteractiveOff();
                sceneLayout->addWidget(canvas, 1);
                overlay = new Overlay(canvas);
                overlay->draw = [this](QPainter &p, QSize size) { drawLabels(p, size); };
                cameraObserver = renderer->GetActiveCamera()->AddObserver(vtkCommand::ModifiedEvent, overlay,
                                                                          &Overlay::updateOverlay);
            }
            else
            {
                sceneLayout->addStretch();
                imageExport->setEnabled(false);
            }
            info->setWordWrap(true);
            info->setTextFormat(Qt::PlainText);
            info->setTextInteractionFlags(Qt::TextSelectableByMouse);
            layout->addWidget(info);
            lookup->SetNumberOfTableValues(256);
            lookup->Build();
            scalarBar->SetLookupTable(lookup);
            scalarBar->SetNumberOfLabels(5);
            scalarBar->SetOrientationToHorizontal();
            scalarBar->SetPosition(.35, .05);
            scalarBar->SetWidth(.6);
            // Reserve separate lines for the field and ticks. VTK otherwise places their
            // baselines too close together when the result pane is short.
            scalarBar->SetHeight(.18);
            scalarBar->SetBarRatio(.28);
            scalarBar->SetTitleRatio(.44);
            scalarBar->SetTextPad(3);
            scalarBar->SetMaximumNumberOfColors(256);
            scalarBar->SetUnconstrainedFontSize(false);
            scalarBar->SetAnnotationTextScaling(false);
            scalarBar->GetTitleTextProperty()->SetJustificationToCentered();
            for (auto *text : {scalarBar->GetTitleTextProperty(), scalarBar->GetLabelTextProperty()})
            {
                text->SetFontSize(18);
                text->ItalicOff();
                text->BoldOff();
                text->ShadowOff();
                text->SetColor(.9, .92, .96);
            }
            panel->hide();
            auto *options = new QVBoxLayout(panel);
            options->setContentsMargins(0, 0, 0, 0);
            options->addWidget(preset);
            list->setHeaderHidden(true);
            options->addWidget(list, 1);
            options->addWidget(appearance);
            opacity->setObjectName("viewportOpacity");
            opacity->setRange(0, 1);
            opacity->setSingleStep(.05);
            lineWidth->setRange(.1, 10);
            lineWidth->setSingleStep(.1);
            pointSize->setRange(1, 20);
            pointSize->setSingleStep(.5);
            threshold->setObjectName("densityThreshold");
            scalars->setObjectName("layerScalars");
            edges->setObjectName("layerEdges");
            lighting->setObjectName("layerLighting");
            lineWidth->setObjectName("layerLineWidth");
            pointSize->setObjectName("layerPointSize");
            scalarVisible->setObjectName("layerScalarBar");
            colormap->setObjectName("layerColormap");
            for (const auto *name : {"viridis", "plasma", "inferno", "cividis", "gray"})
            {
                colormap->addItem(name, name);
            }
            form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
            for (auto *input : {opacity, lineWidth, pointSize})
            {
                input->setKeyboardTracking(false);
            }
            for (auto *input : QList<QWidget *>{color, opacity, lineWidth, pointSize, lighting, scalars, edges,
                                                threshold, colormap, scalarVisible})
            {
                form->addRow(new QLabel, input);
            }
            connect(modeCombo, &QComboBox::currentIndexChanged, q, [this] { refresh(false); });
            connect(parts, &QComboBox::currentIndexChanged, q,
                    [this]
                    {
                        if (modeCombo->currentIndex() == 0)
                        {
                            refresh(false);
                        }
                    });
            connect(cases, &QComboBox::currentIndexChanged, q, [this] { refresh(mode == Mode::Definition); });
            connect(scale, &QDoubleSpinBox::valueChanged, q, [this] { refresh(true); });
            connect(threshold, &QDoubleSpinBox::valueChanged, q,
                    [this](double value)
                    {
                        const auto path = q->selectedComponentPath();
                        if (path.value(0) == "Material")
                        {
                            thresholds.insert(path.at(1), value);
                            preset->setCurrentIndex(preset->findData("custom"));
                            refresh(true);
                        }
                    });
            connect(preset, &QComboBox::currentIndexChanged, q,
                    [this]
                    {
                        applyPreset();
                        if (mode == Mode::Result && preset->currentData() != "custom")
                        {
                            fitCamera();
                        }
                    });
            connect(view, &QComboBox::activated, q,
                    [this](int i)
                    {
                        view->setCurrentIndex(0);
                        if (i > 0)
                        {
                            camera(i - 1);
                        }
                    });
            connect(fit, &QPushButton::clicked, q, [this] { fitCamera(); });
            connect(flightButton, &QPushButton::clicked, q, [this] { openFlight(); });
            movement.setInterval(16);
            connect(&movement, &QTimer::timeout, q, [this] { advanceFlight(); });
            const auto changeSection = [this]
            {
                if (highlight && selection.setKind.isEmpty())
                {
                    clearHighlight();
                    status();
                    emit q->facePicked({}, {});
                }
                applySection();
            };
            connect(clip, &QCheckBox::toggled, q, changeSection);
            connect(position, &QSlider::valueChanged, q, changeSection);
            connect(reverse, &QCheckBox::toggled, q, changeSection);
            connect(axis, &QComboBox::currentIndexChanged, q, changeSection);
            connect(parallel, &QAction::toggled, q,
                    [this](bool enabled)
                    {
                        renderer->GetActiveCamera()->SetParallelProjection(enabled);
                        if (enabled)
                        {
                            fly->setChecked(false);
                        }
                        fitCamera();
                    });
            connect(fly, &QAction::toggled, q,
                    [this](bool enabled)
                    {
                        if (enabled)
                        {
                            parallel->setChecked(false);
                            if (canvas)
                            {
                                canvas->setFocus();
                            }
                        }
                        else
                        {
                            stopFlight();
                        }
                        status();
                    });
            connect(markers, &QAction::toggled, q,
                    [this](bool enabled)
                    {
                        if (canvas)
                        {
                            axes->SetEnabled(enabled);
                            if (enabled)
                            {
                                axes->InteractiveOff();
                            }
                            render();
                        }
                    });
            connect(labels, &QAction::toggled, q, [this] { applyStyle(); });
            connect(background, &QAction::triggered, q,
                    [this]
                    {
                        const auto *rgb = renderer->GetBackground();
                        const auto color = QColorDialog::getColor(QColor::fromRgbF(rgb[0], rgb[1], rgb[2]), q);
                        if (!color.isValid())
                        {
                            return;
                        }
                        renderer->SetBackground(color.redF(), color.greenF(), color.blueF());
                        const auto contrast = color.lightnessF() < .5 ? .94 : .11;
                        scalarBar->GetTitleTextProperty()->SetColor(contrast, contrast, contrast);
                        scalarBar->GetLabelTextProperty()->SetColor(contrast, contrast, contrast);
                        render();
                    });
            connect(rotate, &QAction::triggered, q,
                    [this]
                    {
                        QDialog dialog(q);
                        dialog.setWindowTitle(rotate->text());
                        auto *form = new QFormLayout(&dialog);
                        const auto angle = [form](const QString &label)
                        {
                            auto *value = new QDoubleSpinBox;
                            value->setRange(-360, 360);
                            value->setSuffix("°");
                            form->addRow(label, value);
                            return value;
                        };
                        auto *yaw = angle(tr("偏航", "Yaw"));
                        auto *pitch = angle(tr("俯仰", "Pitch"));
                        auto *roll = angle(tr("滚转", "Roll"));
                        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
                        form->addRow(buttons);
                        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
                        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
                        if (dialog.exec() != QDialog::Accepted)
                        {
                            return;
                        }
                        auto *cam = renderer->GetActiveCamera();
                        cam->Azimuth(yaw->value());
                        cam->Elevation(pitch->value());
                        cam->OrthogonalizeViewUp();
                        cam->Roll(roll->value());
                        renderer->ResetCameraClippingRange();
                        render();
                    });
            connect(imageExport, &QAction::triggered, q,
                    [this]
                    {
                        const auto path =
                            FileDialog::getSaveFileName(q, imageExport->text(), "view.png", "PNG (*.png)");
                        if (!path.isEmpty() && !q->screenshot().save(path))
                        {
                            QMessageBox::warning(q, imageExport->text(), tr("无法保存图像", "Could not save image"));
                        }
                    });
            connect(surfaceExport, &QAction::triggered, q,
                    [this]
                    {
                        const auto path = FileDialog::getSaveFileName(q, surfaceExport->text(), "surfaces.stl",
                                                                      "STL (*.stl);;OBJ (*.obj)");
                        if (!path.isEmpty() && !q->exportMesh(path))
                        {
                            QMessageBox::warning(q, surfaceExport->text(),
                                                 tr("无法导出可见曲面", "Could not export visible surfaces"));
                        }
                    });
            connect(list, &QTreeWidget::currentItemChanged, q,
                    [this]
                    {
                        updateControls();
                        if (mode == Mode::Result)
                        {
                            updateLegend();
                            render();
                        }
                    });
            connect(list, &QTreeWidget::itemChanged, q,
                    [this](QTreeWidgetItem *entry)
                    {
                        const auto row = list->indexOfTopLevelItem(entry);
                        if (row >= 0 && row < items.size())
                        {
                            items[row].style.visible = entry->checkState(0) == Qt::Checked;
                            customize();
                        }
                    });
            auto bind = [this](auto *widget, auto signal, auto member)
            {
                connect(widget, signal, q,
                        [this, member](auto value)
                        {
                            if (auto *style = currentStyle())
                            {
                                style->*member = value;
                                customize();
                            }
                        });
            };
            bind(opacity, &QDoubleSpinBox::valueChanged, &Style::opacity);
            bind(lineWidth, &QDoubleSpinBox::valueChanged, &Style::width);
            bind(pointSize, &QDoubleSpinBox::valueChanged, &Style::pointSize);
            bind(edges, &QCheckBox::toggled, &Style::edges);
            bind(lighting, &QCheckBox::toggled, &Style::lighting);
            bind(scalars, &QCheckBox::toggled, &Style::scalars);
            bind(scalarVisible, &QCheckBox::toggled, &Style::scalarBar);
            bind(colormap, &QComboBox::currentTextChanged, &Style::colormap);
            connect(color, &QPushButton::clicked, q,
                    [this]
                    {
                        const auto *style = currentStyle();
                        if (!style)
                        {
                            return;
                        }
                        const auto value = QColorDialog::getColor(style->color, q);
                        if (value.isValid() && currentStyle())
                        {
                            currentStyle()->color = value;
                            customize();
                        }
                    });
            applySection();
            translate();
        }

        ~State()
        {
            cancelWorker();
            if (canvas)
            {
                renderer->GetActiveCamera()->RemoveObserver(cameraObserver);
                canvas->removeEventFilter(q);
                axes->EnabledOff();
                axes->SetInteractor(nullptr);
            }
        }

        void translate()
        {
            const QSignalBlocker modeBlock(modeCombo);
            viewLabel->setText(tr("视图：", "View:"));
            partLabel->setText(tr("部件：", "Part:"));
            stepLabel->setText(tr("工况：", "Step:"));
            modeCombo->setItemText(0, tr("部件", "Part"));
            modeCombo->setItemText(1, tr("装配体", "Assembly"));
            view->clear();
            view->addItems(
                {tr("切换视角…", "View direction…"), tr("正等轴测", "Isometric"), "+X", "−X", "+Y", "−Y", "+Z", "−Z"});
            view->setToolTip(tr("轴向视角从所选轴的正向或负向看向模型。",
                                "Axial views look toward the model from the selected positive or negative axis."));
            flightButton->setText(tr("漫游…", "Fly through…"));
            flightButton->setToolTip(tr("打开独立透视视图，用键盘移动，按住鼠标左键转向。",
                                        "Open an independent perspective view. Move with the keyboard and hold the "
                                        "left mouse button to look around."));
            position->setToolTip(
                tr("沿所选全局坐标轴移动剖切平面", "Move the section plane along the selected global axis"));
            clip->setText(tr("剖视", "Section"));
            reverse->setText(tr("反向", "Reverse"));
            parts->setToolTip(tr("装配体或零件", "Assembly or part"));
            cases->setToolTip(tr("工况", "Load case"));
            cases->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            cases->setMinimumContentsLength(16);
            parts->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            parts->setMinimumContentsLength(14);
            scale->setToolTip(tr("变形放大倍数", "Deformation scale"));
            threshold->setToolTip(
                tr("范围为 0–1，仅影响显示。低于阈值的区域隐藏；单元中至少一个节点达到阈值时保留该单元。",
                   "Range: 0–1. Affects visualization only. Cells remain visible when at least one node reaches the "
                   "threshold."));
            preset->setToolTip(tr("显示预设", "View preset"));
            fit->setText(tr("适应窗口", "Fit to window"));
            fit->setToolTip(
                tr("Home 适应窗口，方向键旋转，+ / − 缩放\n单指旋转，双指平移、捏合缩放或扭转，双击适应窗口，长按打开菜单。",
                   "Home to fit, arrow keys to orbit, + / − to zoom\nDrag to orbit, use two fingers to pan, pinch or "
                   "twist, double-tap to fit and hold for the menu."));
            showLayers->setText(tr("图层", "Layers"));
            parallel->setText(tr("平行投影", "Parallel projection"));
            fly->setText(tr("漫游 (WASD / QE)", "Fly (WASD / QE)"));
            markers->setText(tr("坐标轴", "Axes"));
            labels->setText(tr("载荷标注", "Load labels"));
            imageExport->setText(tr("保存图像…", "Save image…"));
            rotate->setText(tr("旋转当前视角…", "Rotate current view…"));
            background->setText(tr("背景颜色…", "Background color…"));
            surfaceExport->setText(tr("导出可见曲面…", "Export visible surfaces…"));
            const auto label = [&](QWidget *widget, const QString &name)
            { static_cast<QLabel *>(form->labelForField(widget))->setText(name); };
            label(color, tr("颜色", "Color"));
            label(opacity, tr("透明度", "Opacity"));
            label(lineWidth, tr("线宽", "Line width"));
            label(pointSize, tr("点大小", "Point size"));
            label(lighting, tr("光照", "Lighting"));
            label(edges, tr("显示网格边线", "Mesh edges"));
            label(threshold, tr("隐藏阈值（相对密度）", "Visibility threshold (relative density)"));
            label(colormap, tr("色图", "Color map"));
            label(scalarVisible, tr("显示色标", "Show color bar"));
            preset->setAccessibleName(tr("视图预设", "View preset"));
            const QSignalBlocker listBlock(list);
            for (int i = 0; i < items.size(); ++i)
            {
                auto *entry = list->topLevelItem(i);
                entry->setText(0, title(items[i].layer));
                entry->setToolTip(0, entry->text(0));
            }
            if (cases->count())
            {
                cases->setItemText(0, caseTitle());
            }
            rebuildPresets(preset->currentData().toString());
            updateLegend();
            updateControls();
            status();
            if (overlay)
            {
                overlay->update();
            }
        }

        QString caseTitle() const
        {
            return mode == Mode::Result ? tr("设计形态", "Design") : tr("(不显示载荷)", "(no load step)");
        }

        void render()
        {
            if (!rebuilding && canvas && canvas->isVisible() && canvas->isValid())
            {
                canvas->renderWindow()->Render();
                overlay->update();
            }
        }

        QString loadText(const Layer &layer) const
        {
            const auto &p = layer.load;
            const auto type = p["type"].toString();
            const auto rp = p["rp_name"].toString();
            const auto target =
                p["instance_name"].toString() + "." + p["set_nodes_name"].toString(p["surface_name"].toString());
            const auto vector = [](const QJsonArray &values)
            {
                QStringList text;
                for (const QJsonValue entry : values)
                {
                    text.append(QString::number(entry.toDouble(), 'g', 6));
                }
                return "[" + text.join(", ") + "]";
            };
            const auto name = "\nname: " + layer.name;
            if (type == "ReferencePoint")
            {
                return "kind: RP" + name + "\ncoordinates: " + vector(p["rp_location"].toArray());
            }
            if (type == "Couple")
            {
                return tr("kind: 耦合", "kind: coupling") + name + "\nRP: " + rp + "\ntarget: " + target;
            }
            if (type.startsWith("BoundaryCondition"))
            {
                const QStringList dofs{"X", "Y", "Z", "Rx", "Ry", "Rz"};
                QStringList fixed;
                for (const QJsonValue dof : p["index_dof"].toArray())
                {
                    fixed.append(dofs.value(dof.toInt()));
                }
                const auto text =
                    type == "BoundaryCondition"
                        ? tr("kind: 边界条件", "kind: boundary condition") + name + "\ntarget: " + target
                        : tr("kind: 参考点边界条件", "kind: RP boundary condition") + name + "\nRP: " + rp;
                return text + "\nfixed: [" + fixed.join(", ") + "]";
            }
            const auto values = p["values"].toArray();
            if (type == "Pressure")
            {
                return tr("kind: 压力", "kind: pressure") + name + "\ntarget: " + target +
                       "\np: " + QString::number(values.at(0).toDouble());
            }
            if (type == "ConcentratedForce" || type == "ConcentratedMoment")
            {
                return (type == "ConcentratedForce" ? tr("kind: 集中力", "kind: concentrated force")
                                                    : tr("kind: 力矩", "kind: moment")) +
                       name + "\nRP: " + rp + (type == "ConcentratedForce" ? "\nFxyz: " : "\nMxyz: ") + vector(values);
            }
            if (type == "Bodyforce")
            {
                return tr("kind: 体力", "kind: body force") + name + "\ntarget: " + p["instance_name"].toString() +
                       "." + p["element_name"].toString() + "\ndensity_xyz: " + vector(values);
            }
            if (type.endsWith("Joint"))
            {
                return (type == "SphericalJoint" ? tr("球铰", "Spherical joint")
                                                 : tr("单自由度关节", "Single-DoF joint")) +
                       " · " + layer.name + "\n" + p["rp_name1"].toString() + " ↔ " + p["rp_name2"].toString() +
                       "\nk = " + QString::number(values.at(0).toDouble());
            }
            if (type == "PenaltyDoF")
            {
                return tr("kind: 自由度罚约束", "kind: DOF penalty") + name + "\nobject: " + p["obj_name"].toString() +
                       " [" + p["obj_type"].toString() + "]\ndof: " + QString::number(p["s"].toInt()) +
                       " · target: " + QString::number(values.at(1).toDouble()) +
                       "\nk: " + QString::number(values.at(0).toDouble());
            }
            if (type.startsWith("Spring"))
            {
                const auto ends = type == "SpringToGround"
                                      ? tr("kind: 对地弹簧", "kind: spring to ground") + name + "\nRP: " + rp +
                                            "\nground: " + vector({values.at(2), values.at(3), values.at(4)})
                                      : tr("kind: 参考点间弹簧", "kind: spring between RPs") + name +
                                            "\nendpoints: " + p["rp_name1"].toString() + " ↔ " +
                                            p["rp_name2"].toString();
                return ends + "\nk: " + QString::number(values.at(0).toDouble()) +
                       " · L0: " + QString::number(values.at(1).toDouble());
            }
            return "kind: " + type + name;
        }

        /// Compensate for VTK applying the tile scale twice to 2D captions.
        void sizeAxisLabels(int scale)
        {
            for (auto *axis : {marker->GetXAxisCaptionActor2D(), marker->GetYAxisCaptionActor2D(),
                               marker->GetZAxisCaptionActor2D()})
            {
                axis->SetWidth(.25 / scale);
                axis->SetHeight(.10 / scale);
                axis->GetCaptionTextProperty()->ShadowOff();
            }
        }

        /// Draw the legend once at final pixel size, independent of VTK tiling and screen DPI.
        void drawLegend(QPainter &paint, QSize size, const FrameStyle &style) const
        {
            auto *table = vtkLookupTable::SafeDownCast(scalarBar->GetLookupTable());
            const auto *range = table->GetTableRange();
            // Export spacing depends on the output font and image, independent of the live pane.
            constexpr int intervals = 4;
            const QFontMetricsF metrics(style.legendFont);
            QStringList ticks;
            double width = 0.;
            for (int i = 0; i <= intervals; ++i)
            {
                const auto value = std::lerp(range[0], range[1], double(i) / intervals);
                ticks.append(QString::number(value, 'g', 4));
                width = std::max(width, metrics.horizontalAdvance(ticks.last()));
            }

            const double line = metrics.height();
            const auto *pos = scalarBar->GetPosition();
            const double left = pos[0] * size.width();
            const double right = std::min((pos[0] + scalarBar->GetWidth()) * size.width(),
                                          size.width() - width / 2. - 2.);
            const double bottom = (1. - pos[1]) * size.height() - line;
            const QRectF bar(left, bottom - .025 * size.height(), right - left, .025 * size.height());
            QLinearGradient gradient(bar.topLeft(), bar.topRight());
            const int colors = table->GetNumberOfTableValues();
            for (int i = 0; i < colors; ++i)
            {
                const auto *rgb = table->GetTableValue(i);
                gradient.setColorAt(double(i) / (colors - 1), QColor::fromRgbF(rgb[0], rgb[1], rgb[2]));
            }
            paint.fillRect(bar, gradient);

            QPainterPath text;
            const auto centered = [&](double x, double y, const QString &label)
            {
                text.addText(x - metrics.horizontalAdvance(label) / 2., y + metrics.ascent(), style.legendFont, label);
            };
            centered(bar.center().x(), bar.top() - line, QString::fromUtf8(scalarBar->GetTitle()));
            int stride = 1;
            while (stride < intervals && bar.width() * stride / intervals < width + .5 * line)
            {
                stride *= 2;
            }
            for (int i = 0; i <= intervals; i += stride)
            {
                centered(std::lerp(left, right, double(i) / intervals), bottom, ticks[i]);
            }
            const auto *rgb = renderer->GetBackground();
            const bool light = QColor::fromRgbF(rgb[0], rgb[1], rgb[2]).lightnessF() > .5;
            paint.setRenderHint(QPainter::Antialiasing);
            if (style.transparent)
            {
                paint.strokePath(text, QPen(Qt::black, std::max(2., .09 * line)));
            }
            paint.fillPath(text, light && !style.transparent ? Qt::black : Qt::white);
        }

        void drawLabels(QPainter &paint, QSize size)
        {
            if (mode != Mode::Definition || modeCombo->currentIndex() != 1 || !labels->isChecked() || items.empty() ||
                size.width() < 48 || size.height() < 40)
            {
                return;
            }
            auto project = [&](double x, double y, double z)
            {
                renderer->SetWorldPoint(x, y, z, 1.);
                renderer->WorldToDisplay();
                const auto *point = renderer->GetDisplayPoint();
                const auto *dimensions = renderer->GetSize();
                return QPointF(point[0] * size.width() / std::max(1, dimensions[0]),
                               size.height() - point[1] * size.height() / std::max(1, dimensions[1]));
            };
            paint.setRenderHint(QPainter::Antialiasing);
            auto font = q->font();
            font.setPixelSize(10);
            paint.setFont(font);
            const auto fm = paint.fontMetrics();
            QList<QRectF> occupied;
            {
                QMap<QString, QColor> entries;
                int longest = 0;
                for (const auto &item : items)
                {
                    if (item.style.visible && item.layer.kind == LayerKind::Surface && !item.layer.instance.isEmpty())
                    {
                        entries.insert(item.layer.instance, item.style.color);
                        longest = std::max(longest, int(item.layer.instance.size()));
                    }
                }
                const QRectF box(size.width() * .05, size.height() * .05,
                                 size.width() * std::clamp(.055 + .008 * longest, .13, .28),
                                 size.height() * std::min(.4, .025 * entries.size()));
                occupied.append(box);
                paint.fillRect(box, preferences.lightTheme ? QColor(248, 248, 248, 204) : QColor(26, 32, 42, 204));
                font.setPixelSize(9);
                paint.setFont(font);
                int row = 0;
                for (auto it = entries.cbegin(); it != entries.cend(); ++it)
                {
                    const double y = box.top() + box.height() * (row++ + .5) / entries.size();
                    paint.fillRect(QRectF(box.left() + 8, y - 2.5, 5, 5), it.value());
                    paint.setPen(preferences.lightTheme ? Qt::black : Qt::white);
                    paint.drawText(QPointF(box.left() + 16, y + 3),
                                   paint.fontMetrics().elidedText(it.key(), Qt::ElideMiddle, int(box.width()) - 20));
                }
                font.setPixelSize(10);
                paint.setFont(font);
            }
            if (axes->GetEnabled())
            {
                occupied.append(QRectF(0., .8 * size.height(), .2 * size.width(), .2 * size.height()));
            }
            double xmin = size.width(), xmax = 0.;
            for (int i = 0; i < 8; ++i)
            {
                const auto corner = project(bounds[i & 1], bounds[2 + ((i >> 1) & 1)], bounds[4 + (i >> 2)]);
                xmin = std::min(xmin, corner.x());
                xmax = std::max(xmax, corner.x());
            }
            constexpr int inset = 7, padding = 5;
            const QRectF frame(inset, inset, size.width() - 2 * inset, size.height() - 2 * inset);
            const int textWidth = int(frame.width()) - 2 * padding;
            const int spacing = fm.height() + 1;
            struct Card
            {
                QRectF box;
                QStringList lines;
            };
            QList<Card> cards;
            for (const auto &item : items)
            {
                const auto &layer = item.layer;
                if (!item.style.visible || layer.kind != LayerKind::Load || layer.label.isEmpty())
                {
                    continue;
                }
                const auto *anchor = layer.mesh->GetCenter();
                const auto point = project(anchor[0], anchor[1], anchor[2]);
                const auto type = layer.load["type"].toString();
                const bool left =
                    type == "ReferencePoint" || (type != "Couple" && point.x() <= (xmin + xmax) * .5 + .1);
                auto lines = loadText(layer).split('\n');
                const auto place = [&]
                {
                    int width = 0;
                    for (auto &line : lines)
                    {
                        line = fm.elidedText(line, Qt::ElideMiddle, textWidth);
                        width = std::max(width, fm.horizontalAdvance(line));
                    }
                    const QSizeF measured(std::min(width, textWidth) + 2 * padding,
                                          lines.size() * spacing + 2 * padding);
                    return placeLabel(frame, measured, point, xmin, xmax, left, occupied);
                };
                auto box = place();
                if (!box.isValid())
                {
                    // A compact name is preferable to obscuring another load's values.
                    lines = {layer.name};
                    box = place();
                    if (!box.isValid())
                    {
                        continue;
                    }
                }
                cards.append({box, std::move(lines)});
                auto leader = type == "Couple" ? QColor(preferences.lightTheme ? "#886327" : "#edc27e")
                                               : themedColor(item.style.color);
                leader.setAlphaF(.68);
                paint.setPen(QPen(leader, 1.));
                paint.drawLine(point, QPointF(std::clamp(point.x(), box.left(), box.right()),
                                              std::clamp(point.y(), box.top(), box.bottom())));
            }
            // Leaders run under the cards so later labels cannot strike through earlier text.
            for (const auto &[box, lines] : std::as_const(cards))
            {
                paint.setPen(Qt::NoPen);
                paint.setBrush(preferences.lightTheme ? QColor(248, 248, 248, 247) : QColor(32, 40, 51, 247));
                paint.drawRoundedRect(box, 4., 4.);
                paint.setPen(QColor(preferences.lightTheme ? "#000000" : "#dce4ee"));
                for (int j = 0; j < lines.size(); ++j)
                {
                    paint.drawText(box.topLeft() + QPointF(padding, padding + fm.ascent() + spacing * j), lines[j]);
                }
            }
        }

        void stopFlight()
        {
            movement.stop();
            pressed.clear();
            pressedButton = Qt::NoButton;
            if (canvas)
            {
                canvas->unsetCursor();
            }
        }

        void advanceFlight()
        {
            const auto dt = std::min(.1, clock.restart() * .001);
            auto *cam = renderer->GetActiveCamera();
            const auto *direction = cam->GetDirectionOfProjection();
            const auto yaw = std::atan2(direction[1], direction[0]);
            const auto forward = double(pressed.contains(Qt::Key_W)) - pressed.contains(Qt::Key_S);
            const auto right = double(pressed.contains(Qt::Key_D)) - pressed.contains(Qt::Key_A);
            const auto up = double(pressed.contains(Qt::Key_E)) - pressed.contains(Qt::Key_Q);
            const double velocity[] = {forward * std::cos(yaw) + right * std::sin(yaw),
                                       forward * std::sin(yaw) - right * std::cos(yaw), up};
            const auto speed = vtkMath::Norm(velocity);
            if (speed == 0.)
            {
                return;
            }
            const auto diagonal = std::hypot(bounds[1] - bounds[0], bounds[3] - bounds[2], bounds[5] - bounds[4]);
            const auto step =
                dt * .3 * (diagonal > 0. ? diagonal : 1.) * (pressed.contains(Qt::Key_Shift) ? 4. : 1.) / speed;
            double eye[3], target[3];
            cam->GetPosition(eye);
            cam->GetFocalPoint(target);
            for (int i = 0; i < 3; ++i)
            {
                eye[i] += step * velocity[i];
                target[i] += step * velocity[i];
            }
            cam->SetPosition(eye);
            cam->SetFocalPoint(target);
            renderer->ResetCameraClippingRange();
            render();
        }

        void openFlight()
        {
            if (flight)
            {
                if (flight->isMinimized())
                {
                    flight->showNormal();
                }
                flight->raise();
                flight->activateWindow();
                return;
            }
            auto *dialog = new QDialog(q);
            flight = dialog;
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setWindowTitle(tr("第一人称漫游", "First-person navigation"));
            auto *layout = new QVBoxLayout(dialog);
            auto *snapshot = new Viewport(dialog);
            auto &s = *snapshot->m_state;
            s.snapshot = true;
            s.mode = mode;
            s.asset = asset;
            s.analysisModels = analysisModels;
            s.chinese = chinese;
            s.translate();
            s.cameraRow->hide();
            s.parallel->setChecked(false);
            s.fly->setChecked(true);
            const QSignalBlocker modeBlock(s.modeCombo);
            s.modeCombo->setCurrentIndex(modeCombo->currentIndex());
            Scene scene;
            for (const auto &item : items)
            {
                scene.layers.append(item.layer);
            }
            s.display(std::move(scene), false);
            s.definitionRow->hide();
            s.sectionRow->hide();
            s.renderer->SetBackground(renderer->GetBackground());
            s.lookup->SetTableRange(lookup->GetTableRange());
            for (qsizetype i = 0; i < items.size(); ++i)
            {
                s.items[i].style = items[i].style;
            }
            s.applyStyle();
            s.markers->setChecked(false);
            s.labels->setChecked(labels->isChecked());
            s.axis->setCurrentIndex(axis->currentIndex());
            s.position->setValue(position->value());
            s.reverse->setChecked(reverse->isChecked());
            s.clip->setChecked(clip->isChecked());
            if (highlight)
            {
                auto *source = vtkPolyDataMapper::SafeDownCast(highlight->GetMapper());
                source->Update();
                s.highlight = actorFor(source->GetInput());
                s.highlight->GetProperty()->DeepCopy(highlight->GetProperty());
                s.highlight->PickableOff();
                s.selection = selection;
                s.renderer->AddActor(s.highlight);
                s.applyStyle();
                s.applySection();
            }
            layout->addWidget(snapshot, 1);
            auto *footer = new QHBoxLayout;
            auto *hint = new QLabel(tr("WASD 水平移动，Q/E 下降或上升。按住鼠标左键或单指拖动转向。"
                                       "Shift 加速，R 或双击触屏复位，Esc 关闭。",
                                       "WASD moves horizontally, Q/E moves down or up. Drag with the left mouse button "
                                       "or one finger to look around. Shift speeds up, R or a double-tap resets the "
                                       "view, and Esc closes it."));
            hint->setWordWrap(true);
            footer->addWidget(hint, 1);
            auto *reset = new QPushButton(tr("复位视角", "Reset view"));
            s.flightReset = reset;
            auto *close = new QPushButton(tr("关闭", "Close"));
            footer->addWidget(reset);
            footer->addWidget(close);
            layout->addLayout(footer);
            vtkNew<vtkCamera> original;
            original->DeepCopy(renderer->GetActiveCamera());
            auto restore = [snapshot, origin = vtkSmartPointer<vtkCamera>(original.GetPointer())]
            {
                snapshot->m_state->stopFlight();
                snapshot->m_state->pendingFit = false;
                auto *cam = snapshot->m_state->renderer->GetActiveCamera();
                cam->DeepCopy(origin);
                cam->ParallelProjectionOff();
                snapshot->m_state->renderer->ResetCameraClippingRange();
                snapshot->m_state->render();
            };
            restore();
            connect(reset, &QPushButton::clicked, dialog, restore);
            connect(reset, &QPushButton::clicked, snapshot,
                    [snapshot]
                    {
                        if (snapshot->m_state->canvas)
                        {
                            snapshot->m_state->canvas->setFocus();
                        }
                    });
            connect(close, &QPushButton::clicked, dialog, &QDialog::accept);
            connect(dialog, &QDialog::finished, q,
                    [this, snapshot]
                    {
                        snapshot->m_state->stopFlight();
                        flight = nullptr;
                    });
            dialog->resize(1100, 760);
            dialog->show();
            if (s.canvas)
            {
                s.canvas->setFocus();
            }
        }

        void fitCamera()
        {
            if (items.empty())
            {
                return;
            }
            auto *cam = renderer->GetActiveCamera();
            auto *matrix = cam->GetViewTransformMatrix();
            const double aspect = renderer->GetTiledAspectRatio();
            if (aspect <= 0.)
            {
                return;
            }
            // Leave the legend below the model when fitting. A manual pan or zoom remains unrestricted.
            const auto height = std::max(1, renderer->GetSize()[1]);
            const double inset = scalarBar->GetVisibility()
                                     ? scalarBar->GetPosition()[1] +
                                           std::min(scalarBar->GetHeight(), scalarBar->GetMaximumHeightInPixels() /
                                                                                static_cast<double>(height))
                                     : 0.;
            const double frame[2] = {.96 * aspect, .96 - inset};
            const double tangent = std::tan(cam->GetViewAngle() * std::numbers::pi / 360.) /
                                   (cam->GetUseHorizontalViewAngle() ? aspect : 1.);
            const auto parallel = cam->GetParallelProjection();
            double lower[3] = {INFINITY, INFINITY, INFINITY}, upper[3] = {-INFINITY, -INFINITY, -INFINITY};
            for (const auto &item : items)
            {
                if (!item.style.visible)
                {
                    continue;
                }
                auto *mesh = item.layer.mesh.GetPointer();
                for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); i++)
                {
                    double x[4] = {0., 0., 0., 1.}, v[4];
                    mesh->GetPoint(i, x);
                    matrix->MultiplyPoint(x, v);
                    for (int j = 0; j < 3; j++)
                    {
                        const auto depth = parallel || j == 2 ? 0. : tangent * v[2];
                        const auto half = j == 2 ? 0. : frame[j] * depth;
                        const auto center = j == 1 ? v[j] + inset * depth : v[j];
                        lower[j] = std::min(lower[j], center - half);
                        upper[j] = std::max(upper[j], center + half);
                    }
                }
            }
            if (!std::isfinite(upper[0]))
            {
                return;
            }
            const double extent = .5 * std::max((upper[0] - lower[0]) / frame[0], (upper[1] - lower[1]) / frame[1]);
            if (parallel && extent > 0.)
            {
                cam->SetParallelScale(extent);
            }
            double target[4] = {.5 * (lower[0] + upper[0]), .5 * (lower[1] + upper[1]), .5 * (lower[2] + upper[2]), 1.};
            target[1] -= inset * extent;
            double world[4], eye[4];
            vtkNew<vtkMatrix4x4> inverse;
            vtkMatrix4x4::Invert(matrix, inverse);
            inverse->MultiplyPoint(target, world);
            target[2] = parallel ? upper[2] + cam->GetParallelScale() / tangent : extent / tangent;
            if (target[2] <= upper[2])
            {
                target[2] = upper[2] + cam->GetDistance();
            }
            inverse->MultiplyPoint(target, eye);
            cam->SetPosition(eye);
            cam->SetFocalPoint(world);
            renderer->ResetCameraClippingRange();
            render();
        }

        void resetCamera()
        {
            if (scalarBar->GetVisibility() && !pendingFit)
            {
                fitCamera();
            }
            else
            {
                renderer->ResetCamera();
            }
        }

        void camera(int index)
        {
            auto *cam = renderer->GetActiveCamera();
            const double directions[][3] = {{1., 1., 1.}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
                                            {0, -1, 0},   {0, 0, 1}, {0, 0, -1}};
            const auto &direction = directions[std::clamp(index, 0, 6)];
            cam->SetFocalPoint(0., 0., 0.);
            cam->SetPosition(direction[0], direction[1], direction[2]);
            cam->SetViewUp(0., index >= 5 ? 1. : 0., index >= 5 ? 0. : 1.);
            cam->OrthogonalizeViewUp();
            pendingFit = canvas && !canvas->isVisible() && !items.empty();
            if (!items.empty())
            {
                resetCamera();
            }
            renderer->ResetCameraClippingRange();
            render();
        }

        QString selectionText() const
        {
            if (!selection.failure.isEmpty())
            {
                return tr("无法高亮集合：", "Cannot highlight set: ") + selection.failure;
            }
            auto text = tr("部件：", "Part: ") + selection.part;
            if (!selection.setKind.isEmpty())
            {
                const bool nodes = selection.setKind == "nodes";
                return text + (nodes ? tr(" | 节点集：", " | Node set: ") : tr(" | 表面集合：", " | Surface set: ")) +
                       selection.name;
            }
            text += tr(" · 面：", " · Surface: ") + selection.name;
            if (!selection.instance.isEmpty() && selection.instance != selection.part)
            {
                text += tr(" · 实例：", " · Instance: ") + selection.instance;
            }
            return text;
        }

        void status()
        {
            const auto text =
                !error.isEmpty()                            ? error
                : worker                                    ? tr("正在生成预览…", "Building preview…")
                : items.empty() && mode != Mode::Definition ? tr("暂无可显示的数据", "No geometry to display")
                : fly->isChecked() ? tr("WASD 移动，QE 升降，拖动鼠标转向，Esc 退出",
                                        "WASD to move, QE for elevation, drag to turn, Esc to exit")
                : !selection.name.isEmpty() || !selection.failure.isEmpty()
                    ? selectionText()
                    : tr("单击表面查看面名称；单击空白处清除选择。",
                         "Click a surface to inspect its name; click the background to clear the selection.");
            info->setVisible(!snapshot && (mode == Mode::Definition || !error.isEmpty()));
            info->setText(error.isEmpty() ? text : text.left(220));
            info->setToolTip(text);
        }

        void applySection()
        {
            const auto enabled = clip->isChecked() && (mode == Mode::Definition || snapshot);
            position->setEnabled(enabled);
            axis->setEnabled(enabled);
            reverse->setEnabled(enabled);
            const int a = axis->currentIndex();
            double origin[] = {0., 0., 0.};
            double normal[] = {0., 0., 0.};
            origin[a] = std::lerp(bounds[2 * a], bounds[2 * a + 1], position->value() / 1000.);
            normal[a] = reverse->isChecked() ? -1. : 1.;
            coordinate->setText(enabled && !items.empty()
                                    ? axis->currentText() + " = " + QString::number(origin[a], 'g', 5)
                                    : QString{});
            section->SetNormal(normal);
            section->SetOrigin(origin);
            auto apply = [&](vtkActor *actor)
            {
                actor->GetMapper()->RemoveAllClippingPlanes();
                if (enabled)
                {
                    actor->GetMapper()->AddClippingPlane(section);
                }
            };
            for (auto &item : items)
            {
                if (item.layer.kind == LayerKind::Load)
                {
                    continue;
                }
                apply(item.actor);
                if (item.accent)
                {
                    apply(item.accent);
                }
            }
            if (highlight)
            {
                apply(highlight);
            }
            render();
        }

        void clearHighlight()
        {
            if (!selection.setKind.isEmpty())
            {
                for (const auto &item : items)
                {
                    item.actor->GetProperty()->SetOpacity(item.style.opacity);
                }
            }
            if (highlight)
            {
                renderer->RemoveActor(highlight);
            }
            highlight = nullptr;
            selection = {};
        }

        void select(const Item &item, const QString &face, qsizetype pickedCell = -1)
        {
            const auto mesh = face.isEmpty() ? item.layer.mesh : faceMesh(item.layer, face, pickedCell);
            highlight = actorFor(mesh);
            highlight->PickableOff();
            highlight->GetMapper()->SetResolveCoincidentTopologyToPolygonOffset();
            auto *property = highlight->GetProperty();
            const auto shade = QColor(preferences.lightTheme ? "#d6a35e" : "#ffb347");
            property->SetColor(shade.redF(), shade.greenF(), shade.blueF());
            property->SetOpacity(.55);
            property->LightingOff();
            highlight->GetMapper()->SetRelativeCoincidentTopologyPolygonOffsetParameters(-1., -1.);
            renderer->AddActor(highlight);
            QString names = face.isEmpty() ? item.layer.name : face;
            if (item.layer.overlaps.contains(pickedCell))
            {
                names = item.layer.overlaps.value(pickedCell).join(", ");
            }
            else if (item.layer.name.startsWith("surface_") && (face.endsWith("_Head") || face.endsWith("_Bottom")))
            {
                names.prepend(item.layer.name + "_All, ");
            }
            selection = {item.layer.part, names, item.layer.instance};
            applySection();
        }

        void pick(const QPointF &p)
        {
            clearHighlight();
            vtkNew<vtkCellPicker> picker;
            picker->SetTolerance(.0005);
            const auto *size = renderer->GetRenderWindow()->GetSize();
            const int x = qRound(p.x() * double(size[0]) / std::max(1, canvas->width()));
            const int y = size[1] - 1 - qRound(p.y() * double(size[1]) / std::max(1, canvas->height()));
            QString picked, part;
            if (picker->Pick(x, y, 0, renderer))
            {
                for (const auto &item : std::as_const(items))
                {
                    if (item.actor != picker->GetActor())
                    {
                        continue;
                    }
                    part = item.layer.part;
                    picked = item.layer.cellNames.value(picker->GetCellId());
                    if (picked.isEmpty())
                    {
                        picked = item.layer.name + (item.layer.name.startsWith("surface_") ? "_All" : "");
                    }
                    select(item, picked, picker->GetCellId());
                    break;
                }
            }
            status();
            render();
            emit q->facePicked(picked, part);
        }

        Style *currentStyle()
        {
            const int row = list->indexOfTopLevelItem(list->currentItem());
            return row >= 0 && row < items.size() ? &items[row].style : nullptr;
        }

        QString title(const Layer &layer) const
        {
            if (mode == Mode::Result && layer.field == "density")
            {
                return layer.part + tr("-密度场", "-Density field");
            }
            if (mode == Mode::Result && (layer.name.startsWith("surface_") || layer.name.startsWith("net_")))
            {
                auto name = layer.part + tr("-曲面 ", "-Surface ") + layer.name.section('_', 1, 1);
                if (layer.kind == LayerKind::Wire)
                {
                    name += tr(" 网格", " mesh");
                }
                if (layer.kind == LayerKind::Net)
                {
                    name += tr(" 控制点网格", " control net");
                }
                return name;
            }
            return layerTitle(layer);
        }

        void updateControls()
        {
            const auto *style = currentStyle();
            appearance->setEnabled(style);
            if (!style)
            {
                return;
            }
            const auto &layer = items[list->indexOfTopLevelItem(list->currentItem())].layer;
            const bool density = layer.field == "density";
            const bool surface = layer.kind != LayerKind::Wire && layer.kind != LayerKind::Net;
            const bool field = !layer.field.isEmpty();
            const QSignalBlocker b1(opacity), b2(edges), b3(lighting), b4(lineWidth), b5(pointSize), b6(scalars),
                b7(colormap), b8(scalarVisible), b9(threshold);
            static_cast<QLabel *>(form->labelForField(scalars))
                ->setText(density ? tr("显示密度云图", "Density contours") : tr("显示结果云图", "Result contours"));
            form->setRowVisible(color, !field || !style->scalars);
            form->setRowVisible(lineWidth, !surface || style->edges);
            form->setRowVisible(pointSize, layer.kind == LayerKind::Net);
            form->setRowVisible(lighting, surface);
            form->setRowVisible(scalars, field);
            form->setRowVisible(edges, surface && field);
            form->setRowVisible(threshold, density);
            if (density)
            {
                threshold->setValue(thresholds.value(layer.part, .5));
            }
            form->setRowVisible(colormap, density && style->scalars);
            form->setRowVisible(scalarVisible, density && style->scalars);
            color->setText(style->color.name());
            QPixmap swatch(18, 18);
            swatch.fill(style->color);
            color->setIcon(QIcon(swatch));
            opacity->setValue(style->opacity);
            lineWidth->setValue(style->width);
            pointSize->setValue(style->pointSize);
            lighting->setChecked(style->lighting);
            edges->setChecked(style->edges);
            scalars->setChecked(style->scalars);
            scalarVisible->setChecked(style->scalarBar);
            colormap->setCurrentText(style->colormap);
        }

        void palette(vtkLookupTable *table, const QString &name)
        {
            // Interpolate the perceptually uniform color scales used by the original result viewer.
            static const QMap<QString, QStringList> scales{
                {"viridis",
                 {"#440154", "#48186a", "#472d7b", "#424086", "#3b528b", "#33638d", "#2c728e", "#26828e", "#21918c",
                  "#1fa088", "#28ae80", "#3fbc73", "#5ec962", "#84d44b", "#addc30", "#d8e219", "#fde725"}},
                {"plasma",
                 {"#0d0887", "#4c02a1", "#7e03a8", "#aa2395", "#cc4778", "#e66c5c", "#f89540", "#fdc527", "#f0f921"}},
                {"inferno",
                 {"#000004", "#210c4a", "#57106e", "#8a226a", "#bc3754", "#e45a31", "#f98e09", "#f9c932", "#fcffa4"}},
                {"cividis",
                 {"#00224e", "#103571", "#434e6c", "#626970", "#7d7c78", "#9c9176", "#bcae6c", "#dec958", "#fee838"}},
                {"gray", {"#000000", "#ffffff"}}};
            const auto colors = scales.value(name, scales["viridis"]);
            for (int i = 0; i < 256; ++i)
            {
                const double t = i * (colors.size() - 1) / 255.;
                const int base = std::min(int(t), int(colors.size()) - 2);
                const QColor a(colors[base]), b(colors[base + 1]);
                table->SetTableValue(i, std::lerp(a.redF(), b.redF(), t - base),
                                     std::lerp(a.greenF(), b.greenF(), t - base),
                                     std::lerp(a.blueF(), b.blueF(), t - base));
            }
        }

        QColor themedColor(const QColor &color) const
        {
            if (!preferences.lightTheme)
            {
                return color;
            }
            static const QHash<QString, QColor> light{
                {"#38c7ce", QColor("#199da7")}, {"#a8f5da", QColor("#218b73")}, {"#e74c3c", QColor("#ca514c")},
                {"#ff8c42", QColor("#c17a34")}, {"#ec4899", QColor("#b54d89")}, {"#398bd0", QColor("#297fbf")},
                {"#8bc8ff", QColor("#23699a")}, {"#4aa3df", QColor("#297fbf")}, {"#dcae67", QColor("#c69c58")},
                {"#edc27e", QColor("#9b722f")}, {"#dfad62", QColor("#ae8137")}, {"#fff0c2", QColor("#9b722f")},
                {"#f1c40f", QColor("#ac851d")}, {"#c084fc", QColor("#8867b0")}, {"#f5f6f8", QColor("#55616c")}};
            return light.value(color.name(), color);
        }

        /// Use the selected visible field for the shared legend, falling back to the first enabled field.
        void updateLegend()
        {
            const Item *legend = nullptr;
            const auto *selectedStyle = currentStyle();
            for (const auto &item : std::as_const(items))
            {
                const auto &style = item.style;
                if (!item.colors || !style.visible || !style.scalars)
                {
                    continue;
                }
                if (!legend || (style.scalarBar && (!legend->style.scalarBar || &style == selectedStyle)))
                {
                    legend = &item;
                }
            }
            if (legend)
            {
                scalarBar->SetLookupTable(legend->colors);
                const auto &layer = legend->layer;
                const auto label = layer.field == "density"                         ? layer.part + " - density"
                                   : layer.field == "U_mag" || layer.field == "|U|" ? QString("U")
                                                                                    : layer.field;
                scalarBar->SetTitle(label.toUtf8().constData());
            }
            scalarBar->SetVisibility(legend && legend->style.scalarBar);
        }

        void applyStyle()
        {
            const QSignalBlocker block(list);
            for (int i = 0; i < items.size(); ++i)
            {
                auto &item = items[i];
                const auto &style = item.style;
                list->topLevelItem(i)->setCheckState(0, style.visible ? Qt::Checked : Qt::Unchecked);
                item.actor->SetVisibility(style.visible);
                if (item.accent)
                {
                    item.accent->SetVisibility(style.visible);
                    const auto type = item.layer.load["type"].toString();
                    const auto tint = themedColor(QColor(item.layer.kind == LayerKind::Surface ? "#f5f6f8"
                                                         : type == "Couple"                    ? "#edc27e"
                                                         : type == "Pressure"                  ? "#a8f5da"
                                                         : type == "ReferencePoint"            ? "#fff0c2"
                                                         : type == "ConcentratedMoment"        ? "#f1c40f"
                                                                                               : "#8bc8ff"));
                    item.accent->GetProperty()->SetColor(tint.redF(), tint.greenF(), tint.blueF());
                }
                auto *mapper = item.actor->GetMapper();
                if (item.colors)
                {
                    mapper->SetScalarVisibility(style.scalars);
                    if (style.scalars && style.visible)
                    {
                        palette(item.colors, style.colormap);
                    }
                }
                auto *prop = item.actor->GetProperty();
                prop->SetOpacity(selection.setKind.isEmpty() ? style.opacity : std::min(.18, style.opacity));
                const auto tint = item.layer.kind == LayerKind::Load ? themedColor(style.color) : style.color;
                prop->SetColor(tint.redF(), tint.greenF(), tint.blueF());
                prop->SetEdgeVisibility(style.edges);
                prop->SetEdgeColor(.17, .24, .31);
                prop->SetRepresentation(style.wireframe ? VTK_WIREFRAME : VTK_SURFACE);
                prop->SetLighting(style.lighting);
                if (style.lighting)
                {
                    prop->SetInterpolation(preferences.smooth ? VTK_PHONG : VTK_FLAT);
                    const bool pressure = item.layer.load["type"] == "Pressure";
                    prop->SetAmbient(pressure ? .4 : preferences.ambient);
                    prop->SetDiffuse(pressure ? .6 : preferences.diffuse);
                    prop->SetSpecular(pressure ? .15 : preferences.specular);
                    prop->SetSpecularPower(preferences.power);
                }
                prop->SetLineWidth(style.width);
                if (item.layer.kind == LayerKind::Net)
                {
                    prop->SetVertexVisibility(true);
                    prop->SetVertexColor(style.color.redF(), style.color.greenF(), style.color.blueF());
                    prop->SetPointSize(style.pointSize);
                    prop->SetRenderPointsAsSpheres(true);
                }
            }
            updateLegend();
            updateControls();
            render();
        }

        void customize()
        {
            const QSignalBlocker block(preset);
            preset->setCurrentIndex(preset->findData("custom"));
            clearHighlight();
            applyStyle();
            status();
        }

        void rebuildPresets(const QString &previous)
        {
            const QSignalBlocker block(preset);
            preset->clear();
            const bool design = mode == Mode::Result && cases->currentData().toString().isEmpty();
            QSet<QString> owners;
            for (const auto &item : std::as_const(items))
            {
                const auto &layer = item.layer;
                if (design && layer.field == "density")
                {
                    preset->addItem(title(layer), key(layer));
                    owners.insert("material/" + layer.part);
                    continue;
                }
                if (!layer.name.startsWith("surface_") || layer.kind != LayerKind::Surface)
                {
                    continue;
                }
                const auto owner = "part/" + layer.part;
                if (design && !owners.contains(owner))
                {
                    owners.insert(owner);
                    preset->addItem(layer.part + tr("-整体曲面", "-All surfaces"), owner);
                }
                const auto name = title(layer);
                preset->addItem(name, key(layer));
                const auto net = netKey(layer);
                if (std::ranges::any_of(items, [&](const Item &other) { return key(other.layer) == net; }))
                {
                    preset->addItem(name + tr("（控制点网格）", " (control net)"), net);
                }
            }
            if (!design || owners.isEmpty())
            {
                preset->insertItem(0, tr("整体曲面", "All surfaces"), "all");
            }
            else if (owners.size() > 1)
            {
                preset->insertItem(0, tr("全部组件-整体视图", "All components-Overview"), "all");
            }
            preset->setVisible(design ? !owners.isEmpty() : preset->count() > 1);
            preset->addItem(tr("自定义", "Custom"), "custom");
            preset->setCurrentIndex(std::max(0, preset->findData(previous)));
        }

        void applyPreset(QTreeWidgetItem *focused = nullptr)
        {
            const auto selection = preset->currentData().toString();
            if (selection == "custom")
            {
                return;
            }
            clearHighlight();
            int chosen = -1;
            for (int i = 0; i < items.size(); ++i)
            {
                auto &item = items[i];
                const auto &layer = item.layer;
                auto &style = item.style;
                const bool net = layer.kind == LayerKind::Net;
                const bool wire = layer.kind == LayerKind::Wire;
                style = {layer.color, layer.opacity, !net && !wire, false,
                         wire || layer.kind == LayerKind::MaterialRegion};
                const auto type = layer.load["type"];
                style.lighting =
                    !net && !wire && type != "BoundaryCondition" && type != "Bodyforce" && type != "ConcentratedForce";
                if ((asset || (mode == Mode::Definition && modeCombo->currentIndex() == 0)) && layer.name == "extern" &&
                    !layer.accent)
                {
                    style.edges = true;
                }
                if (net)
                {
                    style.width = 1.5;
                }
                if (selection != "all")
                {
                    const bool wholePart = selection == "part/" + layer.part;
                    style.visible = wholePart ? layer.kind == LayerKind::Surface
                                              : key(layer) == selection || netKey(layer) == selection;
                    if (style.visible && !wholePart)
                    {
                        style.opacity = 1.;
                    }
                }
                if (mode == Mode::Mesh && i < analysisModels.size())
                {
                    const auto &model = analysisModels[i];
                    style.opacity = model.opacity;
                    style.edges = model.edges;
                    style.lighting = model.lighting;
                    style.scalars = model.contour;
                }
                if (style.visible && (chosen < 0 || net))
                {
                    chosen = i;
                }
            }
            const QSignalBlocker block(list);
            list->setCurrentItem(focused ? focused : list->topLevelItem(chosen));
            applyStyle();
            status();
        }

        void drawBounds()
        {
            const QColor color(preferences.lightTheme ? "#000000" : "#dce4ee");
            const auto tint = [&color](auto *property)
            { property->SetColor(color.redF(), color.greenF(), color.blueF()); };

            vtkNew<vtkOutlineSource> outline;
            outline->SetBounds(bounds);
            outline->Update();
            auto box = actorFor(outline->GetOutput());
            box->PickableOff();
            box->UseBoundsOff();
            box->GetProperty()->LightingOff();
            tint(box->GetProperty());
            renderer->AddActor(box);

            vtkNew<vtkCubeAxesActor> labels;
            labels->SetCamera(renderer->GetActiveCamera());
            labels->SetBounds(bounds);
            labels->SetFlyModeToOuterEdges();
            labels->SetTickLocationToOutside();
            labels->SetUseTextActor3D(false);
            labels->PickableOff();
            labels->UseBoundsOff();
            labels->SetXTitle("X");
            labels->SetYTitle("Y");
            labels->SetZTitle("Z");
            tint(labels->GetXAxesLinesProperty());
            tint(labels->GetYAxesLinesProperty());
            tint(labels->GetZAxesLinesProperty());
            for (int i = 0; i < 3; ++i)
            {
                vtkNew<vtkStringArray> limits;
                for (int j = 0; j < 2; ++j)
                {
                    limits->InsertNextValue(QString::number(bounds[i * 2 + j], 'g', 6).toStdString());
                }
                labels->SetAxisLabels(i, limits);
                for (auto *text : {labels->GetLabelTextProperty(i), labels->GetTitleTextProperty(i)})
                {
                    tint(text);
                    text->SetFontSize(12);
                }
            }
            renderer->AddActor(labels);
        }

        void display(Scene scene, bool preserve)
        {
            // Avoid drawing a half-built scene while controls synchronize with a new time step.
            QScopedValueRollback<bool> updating(rebuilding, true);
            const bool analysis = mode == Mode::Mesh;
            const double fraction = analysis ? .18 : .20;
            axes->SetViewport(0., 0., fraction, fraction);
            const auto colorAxis = [](vtkProperty *shaft, vtkProperty *tip, QColor c)
            {
                for (auto *part : {shaft, tip})
                {
                    part->SetColor(c.redF(), c.greenF(), c.blueF());
                    part->SetLineWidth(2.);
                    part->SetAmbient(.5);
                }
            };
            colorAxis(marker->GetXAxisShaftProperty(), marker->GetXAxisTipProperty(),
                      QColor(analysis ? "#df624f" : "#ff6347"));
            colorAxis(marker->GetYAxisShaftProperty(), marker->GetYAxisTipProperty(),
                      QColor(analysis ? "#53a76a" : "#2e8b57"));
            colorAxis(marker->GetZAxisShaftProperty(), marker->GetZAxisTipProperty(),
                      QColor(analysis ? "#518bd4" : "#0000ff"));
            const auto label = QColor(preferences.lightTheme ? "#000000" : "#e7ebf0");
            for (auto *axis :
                 {marker->GetXAxisCaptionActor2D(), marker->GetYAxisCaptionActor2D(), marker->GetZAxisCaptionActor2D()})
            {
                axis->GetCaptionTextProperty()->SetColor(label.redF(), label.greenF(), label.blueF());
            }
            const bool keepCamera =
                preserve &&
                std::ranges::any_of(items, [](const Item &item) { return item.layer.mesh->GetNumberOfPoints() > 0; });
            const bool added =
                mode == Mode::Definition && keepCamera &&
                std::ranges::any_of(scene.layers,
                                    [&](const Layer &layer)
                                    {
                                        return layer.kind != LayerKind::Load &&
                                               std::ranges::none_of(items, [&](const Item &item)
                                                                    { return key(layer) == key(item.layer); });
                                    });
            // Keep the logical set, never the old mesh, through edits and asynchronous previews.
            const auto savedSelection = selection;
            const auto previous = preserve ? preset->currentData().toString() : QString{};
            const int row = list->indexOfTopLevelItem(list->currentItem());
            const auto active = preserve && mode == Mode::Result && row >= 0 ? key(items.at(row).layer) : QString{};
            QTreeWidgetItem *focused = nullptr;
            QMap<QString, Style> styles;
            if (previous == "custom")
            {
                for (const auto &item : std::as_const(items))
                {
                    styles.insert(key(item.layer), item.style);
                }
            }
            const QSignalBlocker block(list);
            list->clear();
            items.clear();
            clearHighlight();
            renderer->RemoveAllViewProps();
            error = scene.errors.join("\n");
            std::fill(std::begin(bounds), std::end(bounds), 0.);
            bool first = true;
            double range[] = {std::numeric_limits<double>::max(), std::numeric_limits<double>::lowest()};
            for (auto &layer : scene.layers)
            {
                const auto id = key(layer);
                const auto style = styles.value(id, {layer.color, layer.opacity, layer.kind != LayerKind::Net});
                auto actor = actorFor(layer.mesh);
                if (layer.kind == LayerKind::MaterialRegion)
                {
                    actor->PickableOff();
                }
                auto *mapper = vtkPolyDataMapper::SafeDownCast(actor->GetMapper());

                if (layer.kind == LayerKind::Load)
                {
                    actor->UseBoundsOff();
                    actor->PickableOff();
                    mapper->SetResolveCoincidentTopologyToPolygonOffset();
                    mapper->SetRelativeCoincidentTopologyPolygonOffsetParameters(-1., -1.);
                }
                else
                {
                    auto *b = layer.mesh->GetBounds();
                    for (int i = 0; i < 3; ++i)
                    {
                        bounds[2 * i] = first ? b[2 * i] : std::min(bounds[2 * i], b[2 * i]);
                        bounds[2 * i + 1] = first ? b[2 * i + 1] : std::max(bounds[2 * i + 1], b[2 * i + 1]);
                    }
                    first = false;
                }
                vtkSmartPointer<vtkLookupTable> colors;
                if (!layer.field.isEmpty() && layer.mesh->GetNumberOfPoints() &&
                    (items.size() >= analysisModels.size() || analysisModels.at(items.size()).contour))
                {
                    const auto name = layer.field.toUtf8();
                    auto *data = layer.mesh->GetPointData()->GetArray(name.constData());
                    mapper->SetScalarModeToUsePointFieldData();
                    if (!data)
                    {
                        data = layer.mesh->GetCellData()->GetArray(name.constData());
                        mapper->SetScalarModeToUseCellFieldData();
                    }
                    if (data)
                    {
                        const bool vectors = data->GetNumberOfComponents() > 1;
                        auto *r = data->GetRange(vectors ? -1 : 0);
                        if (layer.field == "density")
                        {
                            // Different materials can have different full-density values and palettes.
                            colors = vtkSmartPointer<vtkLookupTable>::New();
                            colors->SetNumberOfTableValues(256);
                            colors->Build();
                            auto *maximum = layer.mesh->GetFieldData()->GetArray("density_max");
                            const double upper = maximum && maximum->GetNumberOfTuples() ? maximum->GetTuple1(0) : r[1];
                            colors->SetTableRange(0., upper);
                        }
                        else
                        {
                            range[0] = std::min(range[0], r[0]);
                            range[1] = std::max(range[1], r[1]);
                            colors = lookup.GetPointer();
                        }
                        colors->SetVectorModeToMagnitude();
                        mapper->SetLookupTable(colors);
                        mapper->UseLookupTableScalarRangeOn();
                        mapper->SelectColorArray(name.constData());
                        mapper->SetColorModeToMapScalars();
                        mapper->ScalarVisibilityOn();
                    }
                    else
                    {
                        error = tr("找不到标量场 ", "Missing field ") + layer.field;
                    }
                }
                renderer->AddActor(actor);
                auto *entry = new QTreeWidgetItem(list, {title(layer)});
                entry->setToolTip(0, entry->text(0));
                entry->setFlags(entry->flags() | Qt::ItemIsUserCheckable);
                if (id == active)
                {
                    focused = entry;
                }
                vtkSmartPointer<vtkActor> accent;
                if (layer.accent && layer.accent->GetNumberOfCells())
                {
                    accent = actorFor(layer.accent);
                    accent->PickableOff();
                    if (layer.kind == LayerKind::Surface)
                    {
                        accent->UseBoundsOff();
                        accent->GetProperty()->SetLineWidth(2.5);
                    }
                    auto *prop = accent->GetProperty();
                    prop->LightingOff();
                    auto *mapper = vtkPolyDataMapper::SafeDownCast(accent->GetMapper());
                    mapper->SetResolveCoincidentTopologyToPolygonOffset();
                    mapper->SetRelativeCoincidentTopologyLineOffsetParameters(-2., -4.);
                    renderer->AddActor(accent);
                }
                items.append({std::move(layer), style, actor, accent, colors});
            }
            if (range[0] <= range[1])
            {
                lookup->SetTableRange(range[0], range[1]);
            }
            if (std::ranges::any_of(items, [](const Item &item) { return item.colors != nullptr; }))
            {
                renderer->AddViewProp(scalarBar);
            }
            const int height = items.empty() ? list->fontMetrics().height() : list->sizeHintForRow(0);
            list->setMaximumHeight(std::min(240, height * std::max(3, int(items.size())) + 2 * list->frameWidth()));
            const bool partView = modeCombo->currentIndex() == 0;
            if (!first && (asset || (mode == Mode::Definition && partView)))
            {
                drawBounds();
            }
            definitionRow->setVisible(mode == Mode::Definition);
            sectionRow->setVisible(mode == Mode::Definition);
            partLabel->setVisible(partView);
            parts->setVisible(partView);
            stepLabel->setVisible(!partView);
            cases->setVisible(!partView);
            surfaceExport->setEnabled(!items.isEmpty());
            rebuildPresets(previous);
            if (previous == "custom")
            {
                list->setCurrentItem(focused ? focused : list->topLevelItem(row < items.size() ? row : 0));
                applyStyle();
            }
            else
            {
                applyPreset(focused);
            }
            applySection();
            if (!keepCamera)
            {
                camera(0);
            }
            else if (added)
            {
                pendingFit = canvas && !canvas->isVisible() && !items.empty();
                resetCamera();
            }
            else
            {
                renderer->ResetCameraClippingRange();
            }
            if (preserve && mode == Mode::Definition && partView && !savedSelection.setKind.isEmpty() &&
                savedSelection.part == parts->currentData().toString())
            {
                q->showPartSet(savedSelection.part, savedSelection.setKind, savedSelection.name);
            }
            rebuilding = false;
            render();
            status();
        }

        void refresh(bool preserve)
        {
            Scene scene;
            const QSignalBlocker caseBlock(cases);
            const auto loadCase = cases->currentData().toString();
            if (mode == Mode::Definition)
            {
                scene = definitionScene(document, directory, previews, loadCase,
                                        modeCombo->currentIndex() == 0 ? parts->currentData().toString() : QString{});
            }
            else if (mode == Mode::Result)
            {
                QString frame = QString::number(iteration) + "/" + loadCase + "/" + QString::number(scale->value());
                if (loadCase.isEmpty())
                {
                    for (auto it = thresholds.cbegin(); it != thresholds.cend(); ++it)
                    {
                        frame += "/" + it.key() + "=" + QString::number(it.value());
                    }
                }
                if (auto *cached = frames.object(frame))
                {
                    scene = *cached;
                }
                else
                {
                    scene = resultScene(directory, iteration, loadCase, scale->value(), thresholds);
                    if (scene.errors.isEmpty() && !scene.layers.isEmpty())
                    {
                        qsizetype cost = 1;
                        for (const auto &layer : std::as_const(scene.layers))
                        {
                            cost += layer.mesh->GetActualMemorySize();
                        }
                        frames.insert(frame, new Scene(scene), cost);
                    }
                }
                QList<Layer> ordered;
                for (auto layer : std::as_const(scene.layers))
                {
                    if (layer.kind == LayerKind::Net)
                    {
                        continue;
                    }
                    ordered.append(layer);
                    if (layer.kind != LayerKind::Surface || !layer.name.startsWith("surface_"))
                    {
                        continue;
                    }
                    const auto net = netKey(layer);
                    layer.name += "_mesh";
                    layer.kind = LayerKind::Wire;
                    layer.color = QColor(preferences.lightTheme ? "#000000" : "#e1e6ee");
                    layer.opacity = 1.;
                    ordered.append(layer);
                    for (const auto &candidate : std::as_const(scene.layers))
                    {
                        if (key(candidate) == net)
                        {
                            ordered.append(candidate);
                        }
                    }
                }
                scene.layers = std::move(ordered);
            }
            else if (mode == Mode::Mesh)
            {
                scene = meshScene(directory, field, fieldScale);
            }
            if (!loadCase.isEmpty() && !scene.cases.contains(loadCase))
            {
                cases->clear();
                refresh(mode == Mode::Definition && preserve);
                return;
            }
            cases->clear();
            cases->addItem(caseTitle(), QString{});
            for (const auto &name : scene.cases)
            {
                cases->addItem(name, name);
            }
            cases->setCurrentIndex(std::max(0, cases->findData(loadCase)));
            display(std::move(scene), preserve);
        }

        void cancelWorker()
        {
            if (worker)
            {
                worker->disconnect(q);
                worker->kill();
                worker->waitForFinished(1500);
                worker->deleteLater();
                worker = nullptr;
            }
            scratch.reset();
        }

        void previewNext()
        {
            if (requests.empty() || worker)
            {
                return;
            }
            const auto part = requests.firstKey();
            const auto request = requests.take(part);
            scratch = std::make_unique<QTemporaryDir>();
            const auto input = scratch->filePath("part.json");
            const auto output = scratch->filePath("preview.json");
            QFile source(input);
            if (!scratch->isValid() || !source.open(QIODevice::WriteOnly) || source.write(request) != request.size())
            {
                error = tr("无法写入预览文件", "Cannot write preview request");
                status();
                return;
            }
            source.close();
            worker = new QProcess(q);
            if (QDir(directory).exists() && !directory.startsWith(":"))
            {
                worker->setWorkingDirectory(directory);
            }
            connect(worker, &QProcess::errorOccurred, q,
                    [this](QProcess::ProcessError reason)
                    {
                        if (reason != QProcess::FailedToStart)
                        {
                            return;
                        }
                        error = worker->errorString();
                        worker->deleteLater();
                        worker = nullptr;
                        status();
                    });
            connect(worker, &QProcess::finished, q,
                    [this, part, output](int exitCode, QProcess::ExitStatus exitStatus)
                    {
                        QFile data(output);
                        const auto stderrText = QString::fromUtf8(worker->readAllStandardError()).trimmed();
                        worker->deleteLater();
                        worker = nullptr;
                        if (exitCode == 0 && exitStatus == QProcess::NormalExit && data.open(QIODevice::ReadOnly))
                        {
                            const auto object = QJsonDocument::fromJson(data.readAll()).object();
                            if (!object.isEmpty())
                            {
                                const auto layer = previewMesh(object);
                                previews.insert(part, layer);
                                emit q->partPreviewReady(part, layer.cadFaceCount);
                            }
                            refresh(true);
                        }
                        else
                        {
                            error = stderrText.isEmpty() ? tr("无法预览零件 ", "Failed to preview part ") + part
                                                         : stderrText;
                        }
                        scratch.reset();
                        previewNext();
                        status();
                    });
            worker->start(desktopExecutable(), {"--worker", "preview", input, output});
            status();
        }
    };

    Viewport::Viewport(QWidget *parent) : QWidget(parent), m_state(std::make_unique<State>(this))
    {
        configure(RenderSettings::read());
        if (m_state->canvas)
        {
            m_state->canvas->installEventFilter(this);
        }
    }

    Viewport::~Viewport() = default;

    void Viewport::closeEvent(QCloseEvent *event)
    {
        if (m_state->flight)
        {
            m_state->flight->close();
        }
        m_state->stopFlight();
        QWidget::closeEvent(event);
    }

    void Viewport::configure(const RenderSettings &settings)
    {
        auto &s = *m_state;
        s.preferences = settings;
        const QSignalBlocker block(s.parallel);
        s.parallel->setChecked(settings.parallel && !s.fly->isChecked());
        s.renderer->GetActiveCamera()->SetParallelProjection(s.parallel->isChecked());
        s.renderer->RemoveAllLights();
        vtkNew<vtkLightKit> lights;
        lights->SetKeyLightIntensity(lights->GetKeyLightIntensity() * settings.intensity);
        lights->AddLightsToRenderer(s.renderer);
        const QColor background(settings.lightTheme ? "#ffffff" : "#0e131c");
        s.renderer->SetBackground(background.redF(), background.greenF(), background.blueF());
        const auto contrast = settings.lightTheme ? 0. : 1.;
        for (auto *text : {s.scalarBar->GetLabelTextProperty(), s.scalarBar->GetTitleTextProperty()})
        {
            text->SetColor(contrast, contrast, contrast);
        }
        if (!s.items.empty())
        {
            s.applyStyle();
            s.renderer->ResetCameraClippingRange();
            s.render();
        }
    }

    void Viewport::refreshSettings()
    {
        const auto settings = RenderSettings::read();
        for (auto *widget : QApplication::allWidgets())
        {
            if (auto *view = qobject_cast<Viewport *>(widget); view && !view->m_state->snapshot)
            {
                view->configure(settings);
            }
        }
    }

    void Viewport::previewSettings()
    {
        vtkNew<vtkSphereSource> sphere;
        sphere->SetCenter(-1., 0., 0.);
        sphere->SetThetaResolution(30);
        sphere->SetPhiResolution(30);
        sphere->Update();
        vtkNew<vtkCylinderSource> cylinder;
        cylinder->SetHeight(1.5);
        cylinder->SetResolution(100);
        vtkNew<vtkTransform> transform;
        transform->Translate(.7, 0., 0.);
        transform->RotateX(90.);
        vtkNew<vtkTransformFilter> rotate;
        rotate->SetTransform(transform);
        rotate->SetInputConnection(cylinder->GetOutputPort());
        rotate->Update();
        Scene scene;
        scene.layers.append({"Sphere", sphere->GetOutput(), LayerKind::Surface, QColor("#71899a")});
        scene.layers.append(
            {"Cylinder", vtkPolyData::SafeDownCast(rotate->GetOutput()), LayerKind::Surface, QColor("#a77b6d")});
        m_state->snapshot = true;
        m_state->mode = State::Mode::Mesh;
        m_state->display(std::move(scene), false);
    }

    void Viewport::setLanguage(bool chinese)
    {
        m_state->chinese = chinese;
        m_state->translate();
    }

    void Viewport::clear()
    {
        auto &s = *m_state;
        s.cancelWorker();
        s.mode = State::Mode::Empty;
        s.previews.clear();
        s.requests.clear();
        s.cachedRequests.clear();
        s.setRequest.clear();
        s.setMesh = {};
        s.document = {};
        s.directory.clear();
        const QSignalBlocker partsBlock(s.parts), caseBlock(s.cases);
        s.parts->clear();
        s.cases->clear();
        s.thresholds.clear();
        invalidateResultCache();
        s.asset = false;
        s.analysisModels.clear();
        s.refresh(false);
    }

    void Viewport::showDefinition(const QJsonObject &document, const QString &baseDirectory)
    {
        auto &s = *m_state;
        const bool preserve = s.mode == State::Mode::Definition && s.directory == baseDirectory &&
                              s.document["label"] == document["label"];
        if (!preserve)
        {
            clear();
        }
        const QSignalBlocker partsBlock(s.parts);
        const auto previous = s.parts->currentData().toString();
        s.mode = State::Mode::Definition;
        s.directory = baseDirectory;
        s.document = document;
        s.parts->clear();

        QMap<QString, QByteArray> requests;
        for (const QJsonValue group : document["root"]["children"].toArray())
        {
            if (group["kind"] != "geometry")
            {
                continue;
            }
            for (const QJsonValue part : group["children"].toArray())
            {
                const auto name = part["name"].toString();
                s.parts->addItem(name, name);
                const auto type = part["params"]["type"].toString();
                if (type != "CADPart" && type != "INPPart")
                {
                    continue;
                }
                requests.insert(name, previewRequest(part.toObject(), baseDirectory));
            }
        }
        s.parts->setCurrentIndex(std::max(0, s.parts->findData(previous)));
        if (requests != s.cachedRequests)
        {
            s.cancelWorker();
            s.previews.removeIf(
                [&](auto it)
                {
                    return !requests.contains(it.key()) || requests.value(it.key()) != s.cachedRequests.value(it.key());
                });
            s.cachedRequests = requests;
            s.requests = requests;
            for (auto it = s.previews.cbegin(); it != s.previews.cend(); ++it)
            {
                s.requests.remove(it.key());
            }
        }
        s.refresh(preserve);
        s.previewNext();
    }

    QJsonArray Viewport::designBounds(const QJsonObject &part, const QString &baseDirectory) const
    {
        const auto name = part["name"].toString();
        if (m_state->previews.contains(name) &&
            m_state->cachedRequests.value(name) != previewRequest(part, baseDirectory))
        {
            return {};
        }
        return partBounds(part, baseDirectory, m_state->previews);
    }

    std::pair<qsizetype, qsizetype> Viewport::showAsset(const QJsonObject &node, const QString &baseDirectory)
    {
        const auto params = node["params"].toObject();
        const auto type = params["type"].toString();
        Scene scene;
        if (node["kind"] == "surface")
        {
            scene.layers.append(boundarySurface(params, baseDirectory, 0));
        }
        else
        {
            QJsonObject part = node;
            if (params["operation_type"] == "StepImport")
            {
                part = {{"kind", "part"},
                        {"name", "asset"},
                        {"params", QJsonObject{{"type", "CADPart"}, {"mesh_size", 1.}}},
                        {"children", QJsonArray{node}}};
            }
            else if (type != "INPPart")
            {
                throw std::runtime_error("Unsupported geometry asset format.");
            }
            scene.layers.append(previewMesh(readPreview(previewRequest(part, baseDirectory))));
        }
        if (scene.layers.empty() || !scene.layers.first().mesh || !scene.layers.first().mesh->GetNumberOfCells())
        {
            throw std::runtime_error(m_state->tr("无法读取几何资产", "Cannot read geometry asset").toStdString());
        }
        auto &layer = scene.layers.first();
        layer.color = QColor("#77838c");
        const auto points = layer.mesh->GetNumberOfPoints();
        const auto cells = layer.mesh->GetNumberOfCells();
        clear();
        m_state->mode = State::Mode::Mesh;
        m_state->asset = type != "mesh_surface";
        m_state->display(std::move(scene), false);
        return {points, cells};
    }

    void Viewport::showPartSet(const QString &partName, const QString &kind, const QString &name)
    {
        auto &s = *m_state;
        s.clearHighlight();
        const int partIndex = s.parts->findData(partName);
        if (name.isEmpty() || partIndex < 0)
        {
            s.status();
            s.render();
            return;
        }
        if (s.modeCombo->currentIndex() != 0 || s.parts->currentIndex() != partIndex)
        {
            const QSignalBlocker block(s.modeCombo), block2(s.parts);
            s.modeCombo->setCurrentIndex(0);
            s.parts->setCurrentIndex(partIndex);
            s.refresh(false);
        }
        try
        {
            const bool nodes = kind == "node" || kind == "nodes";
            vtkSmartPointer<vtkPolyData> mesh;
            if (!nodes)
            {
                for (const auto &item : std::as_const(s.items))
                {
                    if (item.layer.part != partName || item.layer.kind != LayerKind::Surface)
                    {
                        continue;
                    }
                    if (name == item.layer.name + "_All" ||
                        (name == item.layer.name && item.layer.cellNames.contains("surface_xmin")))
                    {
                        mesh = item.layer.mesh;
                        break;
                    }
                    if (item.layer.hasFace(name))
                    {
                        mesh = faceMesh(item.layer, name);
                        break;
                    }
                }
            }
            if (!mesh)
            {
                QJsonObject part;
                QJsonArray geometry;
                for (const QJsonValue group : s.document.value("root")["children"].toArray())
                {
                    if (group["kind"] == "geometry")
                    {
                        for (const QJsonValue candidate : group["children"].toArray())
                        {
                            if (candidate["name"] == partName)
                            {
                                part = candidate.toObject();
                            }
                        }
                    }
                    else if (group["kind"] == "updater")
                    {
                        geometry = group["params"]["geometry"].toArray();
                    }
                }
                auto input = QJsonDocument::fromJson(previewRequest(part, s.directory)).object();
                input.insert("sets", true);
                const auto type = part.value("params")["type"].toString();
                if (type != "INPPart" && type != "CADPart")
                {
                    // Build just the selected region. Only the "all" node set needs interior points.
                    input.insert("selection", name);
                    input.insert("geometry", geometry);
                }
                const auto request = QJsonDocument(input).toJson(QJsonDocument::Compact);
                if (s.setRequest != request)
                {
                    s.setMesh = readPreview(request);
                    s.setRequest = request;
                }
                const auto vertices = s.setMesh["vertices"].toArray();
                if (nodes)
                {
                    vtkNew<vtkPoints> points;
                    vtkNew<vtkCellArray> cells;
                    for (const QJsonValue index : s.setMesh.value("node_sets")[name].toArray())
                    {
                        const auto position = vertices.at(index.toInt()).toArray();
                        const auto id = points->InsertNextPoint(position.at(0).toDouble(), position.at(1).toDouble(),
                                                                position.at(2).toDouble());
                        cells->InsertNextCell(1, &id);
                    }
                    mesh = vtkSmartPointer<vtkPolyData>::New();
                    mesh->SetPoints(points);
                    mesh->SetVerts(cells);
                }
                else
                {
                    mesh = previewMesh({{"vertices", vertices}, {"triangles", s.setMesh.value("surfaces")[name]}}).mesh;
                }
            }
            if (!mesh || !mesh->GetNumberOfCells())
            {
                throw std::runtime_error(name.toStdString());
            }
            for (const auto &item : s.items)
            {
                item.actor->GetProperty()->SetOpacity(std::min(.18, item.style.opacity));
            }
            s.highlight = actorFor(mesh);
            s.highlight->PickableOff();
            s.highlight->UseBoundsOff();
            const auto color = QColor(s.preferences.lightTheme ? "#d6a35e" : "#ffb347");
            auto *property = s.highlight->GetProperty();
            property->SetColor(color.redF(), color.greenF(), color.blueF());
            property->LightingOff();
            property->SetPointSize(9.);
            property->SetRenderPointsAsSpheres(nodes);
            s.highlight->GetMapper()->SetResolveCoincidentTopologyToPolygonOffset();
            s.highlight->GetMapper()->SetRelativeCoincidentTopologyPolygonOffsetParameters(-2., -2.);
            s.renderer->AddActor(s.highlight);
            s.selection = {partName, name, {}, nodes ? "nodes" : "surfaces"};
            s.applySection();
        }
        catch (const std::exception &error)
        {
            s.selection.failure = QString::fromUtf8(error.what());
        }
        s.status();
        s.render();
    }

    QWidget *Viewport::layerControls() const
    {
        return m_state->panel;
    }

    QStringList Viewport::selectedComponentPath() const
    {
        const auto &s = *m_state;
        const auto row = s.list->indexOfTopLevelItem(s.list->currentItem());
        if (row < 0 || row >= s.items.size())
        {
            return {};
        }
        const auto &layer = s.items.at(row).layer;
        return {layer.field == "density" ? "Material" : "Part", layer.part};
    }

    void Viewport::showAnalysis(const QList<AnalysisModel> &models, const QString &field, bool deformed)
    {
        auto &s = *m_state;
        const bool preserve = s.mode == State::Mode::Mesh;
        if (!preserve && s.mode != State::Mode::Empty)
        {
            clear();
        }
        s.mode = State::Mode::Mesh;
        s.asset = false;
        s.analysisModels = models;
        Scene scene;
        for (const auto &model : models)
        {
            auto mesh = meshScene(model.vtpPath, field, deformed ? 1. : 0.);
            scene.layers.append(mesh.layers);
            scene.errors.append(mesh.errors);
        }
        s.display(std::move(scene), preserve);
    }

    void Viewport::showResult(const QString &runDirectory, int iteration)
    {
        auto &s = *m_state;
        const bool preserve = s.mode == State::Mode::Result && s.directory == runDirectory;
        if (!preserve)
        {
            clear();
        }
        s.mode = State::Mode::Result;
        s.directory = runDirectory;
        s.iteration = iteration;
        s.refresh(preserve);
    }

    void Viewport::invalidateResultCache()
    {
        m_state->frames.clear();
    }

    void Viewport::showMesh(const QString &filePath, const QString &scalarName, double scale)
    {
        auto &s = *m_state;
        if (s.mode != State::Mode::Mesh)
        {
            clear();
        }
        s.mode = State::Mode::Mesh;
        s.asset = false;
        s.analysisModels.clear();
        const auto preserve = s.directory == filePath;
        s.directory = filePath;
        s.field = scalarName;
        s.fieldScale = scale;
        s.refresh(preserve);
    }

    void Viewport::selectObject(const QString &name)
    {
        auto &s = *m_state;
        s.clearHighlight();
        for (const auto &item : std::as_const(s.items))
        {
            const auto &layer = item.layer;
            if (name.isEmpty())
            {
                break;
            }
            if (layer.name == name || layer.part == name || layer.instance == name)
            {
                s.select(item, {});
                break;
            }
            if (layer.hasFace(name))
            {
                s.select(item, name);
                break;
            }
        }
        s.status();
        s.render();
    }

    int Viewport::layerCount() const
    {
        return int(m_state->items.size());
    }

    QString Viewport::message() const
    {
        return m_state->info->text();
    }

    QImage Viewport::screenshot() const
    {
        m_state->render();
        if (!m_state->canvas)
        {
            return {};
        }
        auto result = m_state->canvas->grabFramebuffer();
        if (!result.isNull())
        {
            QPainter paint(&result);
            m_state->drawLabels(paint, m_state->canvas->size());
        }
        return result;
    }

    bool Viewport::hasContours() const
    {
        const auto &s = *m_state;
        return std::ranges::any_of(s.items, [](const auto &item)
                                   { return item.colors && item.style.visible && item.style.scalars; });
    }

    FrameStyle Viewport::frameStyle() const
    {
        const auto &s = *m_state;
        auto legendFont = font();
        legendFont.setPixelSize(s.scalarBar->GetLabelTextProperty()->GetFontSize());
        return {legendFont, hasContours() && s.scalarBar->GetVisibility(), s.markers->isChecked(), false};
    }

    QImage Viewport::screenshot(const QSize &size, const FrameStyle &style) const
    {
        auto &s = *m_state;
        auto *canvas = s.canvas;
        if (!canvas || !canvas->isValid() || size.isEmpty())
        {
            return {};
        }
        double background[3];
        s.renderer->GetBackground(background);
        const auto alpha = s.renderer->GetBackgroundAlpha();
        const auto legend = s.scalarBar->GetVisibility();
        const auto axes = s.axes->GetEnabled();
        auto *window = canvas->renderWindow();
        const QSize original(window->GetSize()[0], window->GetSize()[1]);
        const auto restore = qScopeGuard(
            [&]
            {
                window->SetSize(original.width(), original.height());
                s.renderer->SetBackground(background);
                s.renderer->SetBackgroundAlpha(alpha);
                s.scalarBar->SetVisibility(legend);
                s.axes->SetEnabled(axes);
                s.sizeAxisLabels(1);
                s.render();
            });
        s.scalarBar->VisibilityOff();
        s.axes->SetEnabled(style.axes);
        // Tile large exports with the same RGBA-capable filter at every resolution.
        const int scale = (std::max(size.width(), size.height()) + 2047) / 2048;
        s.sizeAxisLabels(scale);
        window->SetSize((size.width() + scale - 1) / scale, (size.height() + scale - 1) / scale);
        vtkNew<vtkWindowToImageFilter> capture;
        capture->SetInput(window);
        capture->SetScale(scale);
        capture->ReadFrontBufferOff();
        if (style.transparent)
        {
            // Render onto transparent black so partially covered pixels contain premultiplied color.
            s.renderer->SetBackground(0., 0., 0.);
            s.renderer->SetBackgroundAlpha(0.);
            capture->SetInputBufferTypeToRGBA();
        }
        capture->Update();
        auto *image = capture->GetOutput();
        const auto *dims = image->GetDimensions();
        const auto format = style.transparent ? QImage::Format_RGBA8888_Premultiplied : QImage::Format_RGB888;
        QImage pixels(static_cast<const uchar *>(image->GetScalarPointer()), dims[0], dims[1],
                      dims[0] * image->GetNumberOfScalarComponents(), format);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        auto result = pixels.flipped(Qt::Vertical).scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
#else
        auto result = pixels.mirrored().scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
#endif
        if (!result.isNull())
        {
            QPainter paint(&result);
            s.drawLabels(paint, size);
            if (style.legend && hasContours())
            {
                s.drawLegend(paint, size, style);
            }
        }
        return result;
    }

    bool Viewport::exportMesh(const QString &filePath) const
    {
        vtkNew<vtkAppendPolyData> append;
        for (const auto &item : std::as_const(m_state->items))
        {
            if (item.style.visible && (item.layer.kind == LayerKind::Surface || item.layer.kind == LayerKind::Field) &&
                item.layer.mesh->GetNumberOfPolys())
            {
                append->AddInputData(item.layer.mesh);
            }
        }
        if (append->GetNumberOfInputConnections(0) == 0)
        {
            return false;
        }
        vtkNew<vtkTriangleFilter> triangles;
        triangles->SetInputConnection(append->GetOutputPort());
        if (filePath.endsWith(".obj", Qt::CaseInsensitive))
        {
            vtkNew<vtkOBJWriter> writer;
            writer->SetFileName(filePath.toUtf8().constData());
            writer->SetInputConnection(triangles->GetOutputPort());
            return writer->Write() && !writer->GetErrorCode();
        }
        vtkNew<vtkSTLWriter> writer;
        writer->SetFileName(filePath.toUtf8().constData());
        writer->SetFileTypeToBinary();
        writer->SetInputConnection(triangles->GetOutputPort());
        return writer->Write() && !writer->GetErrorCode();
    }

    bool Viewport::eventFilter(QObject *watched, QEvent *event)
    {
        auto &s = *m_state;
        if (watched != s.canvas)
        {
            return QWidget::eventFilter(watched, event);
        }
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show)
        {
            s.overlay->setGeometry(s.canvas->rect());
            const int font = s.scalarBar->GetLabelTextProperty()->GetFontSize();
            const double width = s.canvas->width() * s.canvas->devicePixelRatioF() * s.scalarBar->GetWidth();
            s.scalarBar->SetMaximumHeightInPixels(qRound(3.6 * font));
            s.scalarBar->SetNumberOfLabels(width < 22 * font ? 3 : 5);
        }
        if (event->type() == QEvent::Show)
        {
            QTimer::singleShot(0, this,
                               [this]
                               {
                                   if (m_state->pendingFit)
                                   {
                                       m_state->pendingFit = false;
                                       m_state->resetCamera();
                                   }
                                   m_state->render();
                               });
        }
        if (s.fly->isChecked())
        {
            if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide ||
                event->type() == QEvent::WindowDeactivate)
            {
                s.stopFlight();
            }
            if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)
            {
                const auto *key = static_cast<QKeyEvent *>(event);
                const auto value = key->key();
                if (value == Qt::Key_W || value == Qt::Key_S || value == Qt::Key_D || value == Qt::Key_A ||
                    value == Qt::Key_Q || value == Qt::Key_E || value == Qt::Key_Shift)
                {
                    if (!key->isAutoRepeat())
                    {
                        if (event->type() == QEvent::KeyPress)
                        {
                            s.pressed.insert(value);
                        }
                        else
                        {
                            s.pressed.remove(value);
                        }
                        if (s.pressed.empty() || (s.pressed.size() == 1 && s.pressed.contains(Qt::Key_Shift)))
                        {
                            s.movement.stop();
                        }
                        else if (!s.movement.isActive())
                        {
                            s.clock.start();
                            s.movement.start();
                        }
                    }
                    return true;
                }
                if (s.flightReset)
                {
                    // Avoid leaking camera/representation shortcuts to the VTK interactor.
                    if (event->type() == QEvent::KeyPress && value == Qt::Key_Escape)
                    {
                        window()->close();
                    }
                    else if (event->type() == QEvent::KeyPress && value == Qt::Key_R && !key->isAutoRepeat())
                    {
                        s.flightReset->click();
                    }
                    return true;
                }
            }
            if (event->type() == QEvent::Wheel || event->type() == QEvent::MouseButtonDblClick ||
                (event->type() == QEvent::MouseMove && s.pressedButton != Qt::LeftButton))
            {
                return true;
            }
        }
        if (event->type() == QEvent::MouseButtonPress)
        {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            s.press = mouse->position();
            s.pressedButton = mouse->button();
            s.dragged = false;
            if (s.fly->isChecked())
            {
                s.canvas->setFocus();
                if (s.pressedButton == Qt::LeftButton)
                {
                    s.canvas->setCursor(Qt::ClosedHandCursor);
                }
                return true;
            }
        }
        if (event->type() == QEvent::MouseMove)
        {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            const auto delta = mouse->position() - s.press;
            if (QPointF::dotProduct(delta, delta) > 25.)
            {
                s.dragged = true;
            }
            if (s.fly->isChecked() && s.pressedButton == Qt::LeftButton && mouse->buttons().testFlag(Qt::LeftButton))
            {
                CameraGestures::lookAround(s.renderer->GetActiveCamera(), delta);
                s.renderer->ResetCameraClippingRange();
                s.press = mouse->position();
                s.render();
                return true;
            }
        }
        // Qt posts a native context menu on press on X11, before VTK has a chance to dolly.
        if (event->type() == QEvent::ContextMenu &&
            static_cast<QContextMenuEvent *>(event)->reason() == QContextMenuEvent::Mouse)
        {
            return true;
        }
        if (event->type() == QEvent::Leave || event->type() == QEvent::Hide)
        {
            s.pressedButton = Qt::NoButton;
        }
        if (event->type() == QEvent::MouseButtonRelease)
        {
            auto *mouse = static_cast<QMouseEvent *>(event);
            const auto button = std::exchange(s.pressedButton, Qt::NoButton);
            if (s.fly->isChecked())
            {
                s.canvas->unsetCursor();
                return true;
            }
            const auto delta = mouse->position() - s.press;
            if (button == mouse->button() && !s.dragged && QPointF::dotProduct(delta, delta) <= 25.)
            {
                QTimer::singleShot(0, this,
                                   [this, button, point = mouse->position()]
                                   {
                                       if (button == Qt::LeftButton && m_state->mode == State::Mode::Definition)
                                       {
                                           m_state->pick(point);
                                       }
                                       else if (button == Qt::RightButton)
                                       {
                                           emit customContextMenuRequested(
                                               m_state->canvas->mapTo(this, point.toPoint()));
                                       }
                                   });
            }
        }
        if (event->type() == QEvent::KeyPress)
        {
            const auto *keyEvent = static_cast<QKeyEvent *>(event);
            if (keyEvent->modifiers().testAnyFlags(Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
            {
                return QWidget::eventFilter(watched, event);
            }
            const auto key = keyEvent->key();
            auto *cam = s.renderer->GetActiveCamera();
            if (key == Qt::Key_Escape && s.fly->isChecked())
            {
                s.fly->setChecked(false);
                return true;
            }
            if (key == Qt::Key_Home)
            {
                s.fitCamera();
                return true;
            }
            if (key == Qt::Key_Plus || key == Qt::Key_Equal || key == Qt::Key_Minus)
            {
                cam->Zoom(key == Qt::Key_Minus ? 1. / 1.15 : 1.15);
                s.render();
                return true;
            }
            if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up || key == Qt::Key_Down)
            {
                if (key == Qt::Key_Left || key == Qt::Key_Right)
                {
                    cam->Azimuth(key == Qt::Key_Left ? -10. : 10.);
                }
                else
                {
                    cam->Elevation(key == Qt::Key_Up ? 10. : -10.);
                }
                cam->OrthogonalizeViewUp();
                s.renderer->ResetCameraClippingRange();
                s.render();
                return true;
            }
            // Keep VTK's application-level exit and representation shortcuts out of the embedded view.
            if (key == Qt::Key_Q || key == Qt::Key_E || key == Qt::Key_W || key == Qt::Key_S)
            {
                return true;
            }
        }
        return QWidget::eventFilter(watched, event);
    }
}
