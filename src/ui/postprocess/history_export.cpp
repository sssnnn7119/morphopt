#include "history_export.h"
#include "component_export.h"
#include "fea_archive.h"
#include "application/kernel.h"
#include "visualization/viewport.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include "widgets/file_dialogs.h"
#include <QFontComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QJsonArray>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QEventLoop>
#include <QProcess>
#include <QProgressBar>
#include <stdexcept>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QVTKOpenGLNativeWidget.h>
#include <QWheelEvent>
#include <QXmlStreamReader>

#include <vtkCamera.h>
#include <vtkMatrix4x4.h>
#include <vtkRenderer.h>
#include <vtkRendererCollection.h>
#include <vtkRenderWindow.h>
#include <algorithm>
#include <cmath>

namespace morphopt::ui
{
    class HistoryExport::Camera
    {
    public:
        vtkRenderer *renderer = nullptr;
        vtkNew<vtkCamera> original;
        QColor color;
        QDoubleSpinBox *eye[3], *angles[3], *height;
        QComboBox *projection;
        QFormLayout *form;

        void sync()
        {
            auto cam = renderer->GetActiveCamera();
            const auto dir = cam->GetDirectionOfProjection();
            const double yaw =
                std::hypot(dir[0], dir[1]) < 1e-10 ? qDegreesToRadians(angles[0]->value()) : std::atan2(dir[1], dir[0]);
            const double pitch = std::asin(std::clamp(dir[2], -1., 1.));
            const auto up = cam->GetViewUp();
            const double roll = std::atan2(up[0] * sin(yaw) - up[1] * cos(yaw),
                                           up[2] * cos(pitch) - sin(pitch) * (up[0] * cos(yaw) + up[1] * sin(yaw)));
            const double pose[] = {yaw, pitch, roll};
            for (int i = 0; i < 3; ++i)
            {
                QSignalBlocker a(angles[i]), b(eye[i]);
                angles[i]->setValue(qRadiansToDegrees(pose[i]));
                eye[i]->setValue(cam->GetPosition()[i]);
            }
            QSignalBlocker a(height), b(projection);
            height->setValue(2 * cam->GetParallelScale());
            projection->setCurrentIndex(cam->GetParallelProjection());
            form->setRowVisible(height, cam->GetParallelProjection());
        }
        ~Camera()
        {
            if (renderer)
            {
                renderer->GetActiveCamera()->DeepCopy(original);
                renderer->SetBackground(color.redF(), color.greenF(), color.blueF());
                renderer->GetRenderWindow()->Render();
            }
        }
    };

    HistoryExport::~HistoryExport() = default;
    int HistoryExport::first() const
    {
        return m_first->value();
    }
    int HistoryExport::last() const
    {
        return m_last->value();
    }
    int HistoryExport::fps() const
    {
        return m_fps->value();
    }
    bool HistoryExport::transparent() const
    {
        return m_format->currentData() == "gif" && m_transparent->isChecked();
    }
    QImage HistoryExport::capture(QSize size) const
    {
        auto font = m_font->currentFont();
        font.setPixelSize(qMax(1, qRound(double(m_fontSize->value()) * size.height() / dimensions().height())));
        return m_scene->screenshot(size, {font, m_legend->isChecked(), m_axes->isChecked(), transparent()});
    }
    QSize HistoryExport::dimensions() const
    {
        return m_resolution->currentData().isValid() ? m_resolution->currentData().toSize()
                                                     : QSize(m_width->value(), m_height->value());
    }
    HistoryExport::HistoryExport(QWidget *parent, Viewport *view, const QString &directory, int step, int lastStep,
                                 bool zh, const QStringList &initial, bool single)
        : QDialog(parent), m_camera(std::make_unique<Camera>()), m_scene(view), m_directory(directory), m_chinese(zh)
    {
        setWindowTitle(zh ? "导出优化历史" : "Export optimization history");
        resize(1080, 700);
        auto layout = new QVBoxLayout(this);
        m_tabs = new QTabWidget;
        layout->addWidget(m_tabs, 1);
        auto animation = new QWidget;
        m_tabs->addTab(animation, zh ? "动画 (MP4 / GIF)" : "Animation (MP4 / GIF)");
        auto cols = new QHBoxLayout(animation);
        auto scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        auto settings = new QWidget;
        auto form = m_camera->form = new QFormLayout(settings);
        form->setContentsMargins(0, 0, 6, 0);
        scroll->setWidget(settings);
        cols->addWidget(scroll);
        auto context = new QLabel(zh ? "导出当前视图中的可见对象，沿用图层设置。"
                                     : "Export the visible objects in the current view using its layer settings.");
        context->setWordWrap(true);
        context->setProperty("textRole", "muted");
        form->addRow(context);
        m_format = new QComboBox;
        m_format->setObjectName("animationFormat");
        m_format->addItem("MP4 (H.264)", "mp4");
        m_format->addItem("GIF", "gif");
        form->addRow(zh ? "动画格式" : "Format", m_format);
        auto spin = [](int low, int high, int val)
        {
            auto s = new QSpinBox;
            s->setRange(low, high);
            s->setValue(val);
            return s;
        };
        m_first = spin(single ? step : 1, single ? step : lastStep, 1);
        m_last = spin(single ? step : 1, single ? step : lastStep, lastStep);
        connect(m_first, &QSpinBox::valueChanged, m_last, &QSpinBox::setMinimum);
        form->addRow(zh ? "起始迭代" : "First iteration", m_first);
        form->addRow(zh ? "结束迭代" : "Last iteration", m_last);
        form->addRow(zh ? "帧率（帧/秒）" : "Frame rate (fps)", m_fps = spin(1, 60, 8));
        m_resolution = new QComboBox;
        auto canvas = view->findChild<QVTKOpenGLNativeWidget *>();
        const auto source = canvas && canvas->width() >= 2 && canvas->height() >= 2 ? canvas->size() : QSize(640, 480);
        for (auto size : {source, QSize(640, 480), QSize(1280, 720), QSize(1920, 1080)})
        {
            if (m_resolution->findData(size) < 0)
            {
                m_resolution->addItem(QString("%1 × %2").arg(size.width()).arg(size.height()), size);
            }
        }
        m_resolution->addItem(zh ? "自定义…" : "Custom…");
        form->addRow(zh ? "分辨率（像素）" : "Resolution (pixels)", m_resolution);
        auto sizes = new QHBoxLayout;
        m_width = spin(1, 65535, source.width());
        m_height = spin(1, 65535, source.height());
        for (auto box : {m_width, m_height})
        {
            box->setKeyboardTracking(false);
            sizes->addWidget(new QLabel(box == m_width ? (zh ? "宽度" : "Width") : (zh ? "高度" : "Height")));
            sizes->addWidget(box, 1);
            connect(box, &QSpinBox::valueChanged, this, &HistoryExport::preview);
        }
        form->addRow("", sizes);
        form->setRowVisible(sizes, false);
        connect(m_resolution, &QComboBox::currentIndexChanged, this,
                [this, sizes, form]
                {
                    form->setRowVisible(sizes, !m_resolution->currentData().isValid());
                    preview();
                });
        auto preset = new QComboBox;
        preset->addItems({zh ? "沿用观察窗口视角" : "Observer camera", zh ? "正等轴测" : "Isometric", "X", "-X", "Y",
                          "-Y", "Z", "-Z"});
        form->addRow(zh ? "取景预设" : "Camera preset", preset);
        auto c = m_camera.get();
        for (bool angle : {false, true})
        {
            auto row = new QHBoxLayout;
            const QStringList labels = angle ? QStringList{zh ? "航向 (°)" : "Yaw (°)", zh ? "俯仰 (°)" : "Pitch (°)",
                                                           zh ? "横滚 (°)" : "Roll (°)"}
                                             : QStringList{"X", "Y", "Z"};
            for (int i = 0; i < 3; ++i)
            {
                auto box = new QDoubleSpinBox;
                (angle ? c->angles : c->eye)[i] = box;
                double limit = angle ? (i == 1 ? 90 : 180) : 1e12;
                box->setDecimals(angle ? 3 : 6);
                box->setRange(-limit, limit);
                box->setKeyboardTracking(false);
                box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                box->setMinimumWidth(box->fontMetrics().horizontalAdvance("−180.000") + 30);
                auto col = new QVBoxLayout;
                col->addWidget(new QLabel(labels[i]));
                col->addWidget(box);
                row->addLayout(col, 1);
                connect(box, &QDoubleSpinBox::valueChanged, this,
                        [this, c]
                        {
                            auto cam = c->renderer->GetActiveCamera();
                            double d = cam->GetDistance(), yaw = qDegreesToRadians(c->angles[0]->value()),
                                   pitch = qDegreesToRadians(c->angles[1]->value()),
                                   roll = qDegreesToRadians(c->angles[2]->value());
                            auto x = c->eye[0]->value(), y = c->eye[1]->value(), z = c->eye[2]->value();
                            cam->SetPosition(x, y, z);
                            cam->SetFocalPoint(x + d * cos(yaw) * cos(pitch), y + d * sin(yaw) * cos(pitch),
                                               z + d * sin(pitch));
                            cam->SetViewUp(sin(roll) * sin(yaw) - cos(roll) * sin(pitch) * cos(yaw),
                                           -sin(roll) * cos(yaw) - cos(roll) * sin(pitch) * sin(yaw),
                                           cos(roll) * cos(pitch));
                            preview();
                        });
            }
            form->addRow(angle ? (zh ? "欧拉角" : "Euler angles") : (zh ? "相机位置" : "Camera position"), row);
        }
        c->projection = new QComboBox;
        c->projection->addItems({zh ? "透视投影" : "Perspective", zh ? "平行投影" : "Parallel"});
        c->projection->setItemData(0, false);
        c->projection->setItemData(1, true);
        form->addRow(zh ? "投影方式" : "Projection", c->projection);
        c->height = new QDoubleSpinBox;
        c->height->setDecimals(8);
        c->height->setRange(1e-8, 1e12);
        c->height->setKeyboardTracking(false);
        form->addRow(zh ? "视野高度（模型单位）" : "View height (model units)", c->height);
        auto background = new QPushButton;
        auto backgroundRow = new QHBoxLayout;
        backgroundRow->addWidget(background, 1);
        m_transparent = new QCheckBox(zh ? "透明背景（仅 GIF）" : "Transparent (GIF only)");
        m_transparent->setObjectName("transparentBackground");
        m_transparent->setEnabled(false);
        backgroundRow->addWidget(m_transparent);
        form->addRow(zh ? "背景" : "Background", backgroundRow);
        const auto style = view->frameStyle();
        const bool contours = view->hasContours();
        auto overlays = new QHBoxLayout;
        m_legend = new QCheckBox(zh ? "颜色条" : "Color bar");
        m_legend->setObjectName("showColorBar");
        m_legend->setEnabled(contours);
        m_legend->setChecked(style.legend);
        m_axes = new QCheckBox(zh ? "坐标系" : "Axes");
        m_axes->setObjectName("showAxes");
        m_axes->setChecked(style.axes);
        overlays->addWidget(m_legend);
        overlays->addWidget(m_axes);
        form->addRow(zh ? "显示" : "Show", overlays);
        auto fontRow = new QHBoxLayout;
        m_font = new QFontComboBox;
        m_font->setObjectName("colorBarFont");
        m_font->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        m_font->setCurrentFont(style.legendFont);
        m_fontSize = spin(6, 512, style.legendFont.pixelSize());
        m_fontSize->setObjectName("colorBarFontSize");
        m_fontSize->setSuffix(" px");
        m_fontSize->setKeyboardTracking(false);
        fontRow->addWidget(m_font, 1);
        fontRow->addWidget(m_fontSize);
        form->addRow(zh ? "颜色条字体" : "Color bar font", fontRow);
        if (!contours)
        {
            auto hint = new QLabel(zh ? "颜色条需要云图。请在「工况与有限元」中开启「显示结果云图」，或在材料视图中开启密度云图。"
                                      : "To export a color bar, turn on Show contours in Load cases and FEA "
                                        "or enable density contours in the material view.");
            hint->setWordWrap(true);
            hint->setProperty("textRole", "muted");
            form->addRow(hint);
        }
        m_font->setEnabled(style.legend);
        m_fontSize->setEnabled(style.legend);
        connect(m_format, &QComboBox::currentIndexChanged, this,
                [this]
                {
                    const bool gif = m_format->currentData() == "gif";
                    m_transparent->setEnabled(gif);
                    if (!gif)
                    {
                        m_transparent->setChecked(false);
                    }
                });
        connect(m_transparent, &QCheckBox::toggled, background, &QWidget::setDisabled);
        connect(m_transparent, &QCheckBox::toggled, this, &HistoryExport::preview);
        connect(m_legend, &QCheckBox::toggled, m_font, &QWidget::setEnabled);
        connect(m_legend, &QCheckBox::toggled, m_fontSize, &QWidget::setEnabled);
        connect(m_legend, &QCheckBox::toggled, this, &HistoryExport::preview);
        connect(m_axes, &QCheckBox::toggled, this, &HistoryExport::preview);
        connect(m_font, &QFontComboBox::currentFontChanged, this, &HistoryExport::preview);
        connect(m_fontSize, &QSpinBox::valueChanged, this, &HistoryExport::preview);
        scroll->setMinimumWidth(qMax(420, form->minimumSize().width() + 24));
        auto right = new QVBoxLayout;
        cols->addLayout(right, 1);
        auto header = new QHBoxLayout;
        auto caption = new QLabel(zh ? "视角预览 · 拖动旋转，Shift + 拖动平移，滚轮缩放"
                                     : "Camera preview · drag to rotate, Shift + drag to pan, scroll to zoom");
        caption->setWordWrap(true);
        header->addWidget(caption, 1);
        auto fit = new QPushButton(zh ? "适应窗口" : "Fit view");
        header->addWidget(fit);
        right->addLayout(header);
        auto frame = new QWidget;
        frame->setMinimumSize(260, 180);
        m_preview = new QLabel(frame);
        m_preview->setAlignment(Qt::AlignCenter);
        m_preview->setFrameShape(QFrame::Box);
        m_preview->setObjectName("animationPreviewOutline");
        m_preview->installEventFilter(this);
        right->addWidget(frame, 1);
        m_error = new QLabel;
        m_error->setWordWrap(true);
        m_error->hide();
        right->addWidget(m_error);
        m_progress = new QProgressBar;
        m_progress->setRange(0, 0);
        m_progress->hide();
        layout->addWidget(m_progress);
        auto actions = new QHBoxLayout;
        actions->addStretch();
        auto cancel = new QPushButton(zh ? "取消" : "Cancel");
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        actions->addWidget(cancel);
        m_export = new QPushButton(zh ? "选择位置并导出…" : "Export to…");
        m_export->setProperty("actionRole", "primary");
        actions->addWidget(m_export);
        layout->addLayout(actions);
        if (canvas && canvas->renderWindow())
        {
            c->renderer = canvas->renderWindow()->GetRenderers()->GetFirstRenderer();
        }
        if (c->renderer)
        {
            auto cam = c->renderer->GetActiveCamera();
            c->original->DeepCopy(cam);
            auto rgb = c->renderer->GetBackground();
            c->color = QColor::fromRgbF(rgb[0], rgb[1], rgb[2]);
            auto paint = [background](QColor color)
            {
                QPixmap icon(20, 20);
                icon.fill(color);
                background->setIcon(icon);
                background->setText(color.name().toUpper());
            };
            paint(c->color);
            c->sync();
            connect(background, &QPushButton::clicked, this,
                    [=, this]
                    {
                        auto color = QColorDialog::getColor(QColor(background->text()), this,
                                                            zh ? "背景颜色" : "Background color");
                        if (color.isValid())
                        {
                            paint(color);
                            c->renderer->SetBackground(color.redF(), color.greenF(), color.blueF());
                            preview();
                        }
                    });
            connect(fit, &QPushButton::clicked, this,
                    [this, c]
                    {
                        c->renderer->ResetCamera();
                        preview();
                    });
            connect(c->projection, &QComboBox::currentIndexChanged, this,
                    [this, cam](int index)
                    {
                        cam->SetParallelProjection(index);
                        preview();
                    });
            connect(c->height, &QDoubleSpinBox::valueChanged, this,
                    [this, cam](double size)
                    {
                        cam->SetParallelScale(size / 2);
                        preview();
                    });
            connect(preset, &QComboBox::activated, this,
                    [this, cam, c](int index)
                    {
                        if (!index)
                        {
                            cam->DeepCopy(c->original);
                        }
                        else
                        {
                            const int views[][3] = {{1, 1, 1},  {1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
                                                    {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
                            auto p = views[index - 1];
                            cam->SetFocalPoint(0, 0, 0);
                            cam->SetPosition(p[0], p[1], p[2]);
                            cam->SetViewUp(0, index > 5, index <= 5);
                            c->renderer->ResetCamera();
                        }
                        preview();
                    });
        }
        else
        {
            animation->setEnabled(false);
        }
        auto timer = new QTimer(this);
        timer->setSingleShot(true);
        connect(timer, &QTimer::timeout, this, &HistoryExport::preview);
        connect(m_last, &QSpinBox::valueChanged, this, [timer] { timer->start(180); });
        components(step, lastStep, initial);
        inp(step, lastStep);
        connect(m_tabs, &QTabWidget::currentChanged, this,
                [this, c](int tab)
                {
                    if (tab == 0)
                    {
                        m_export->setEnabled(c->renderer && m_scene->layerCount() > 0);
                        QTimer::singleShot(0, this, &HistoryExport::preview);
                    }
                });
        connect(m_export, &QPushButton::clicked, this,
                [this, initial, zh, timer]
                {
                    auto name = initial.isEmpty() ? QString("history") : QFileInfo(initial.last()).fileName();
                    const auto tab = m_tabs->currentIndex();
                    if (tab == 0)
                    {
                        timer->stop();
                        preview();
                        if (m_error->isVisible() || !saveAnimation)
                        {
                            return;
                        }
                        const auto suffix = m_format->currentData().toString();
                        const auto filter = suffix == "gif" ? (zh ? "GIF 动图 (*.gif)" : "Animated GIF (*.gif)")
                                                            : (zh ? "MP4 视频 (*.mp4)" : "MP4 video (*.mp4)");
                        m_destination = FileDialog::getSaveFileName(
                            this, windowTitle(), QDir(m_directory).filePath(name + "." + suffix), filter);
                        if (m_destination.isEmpty())
                        {
                            return;
                        }
                    }
                    m_progress->show();
                    m_tabs->setEnabled(false);
                    m_export->setEnabled(false);
                    bool done = false;
                    try
                    {
                        done = tab == 0 ? saveAnimation(m_destination) : tab == 1 ? m_components() : m_inp();
                    }
                    catch (const std::exception &error)
                    {
                        if (isVisible())
                        {
                            QMessageBox message(QMessageBox::Warning, windowTitle(),
                                                zh ? "导出失败，详细信息见工作进程输出。"
                                                   : "Export failed. See the worker output for details.",
                                                QMessageBox::Ok, this);
                            const auto details = QString::fromUtf8(error.what());
                            message.setInformativeText(details.trimmed().section('\n', -1));
                            message.setDetailedText(details);
                            message.exec();
                        }
                    }
                    m_progress->hide();
                    m_tabs->setEnabled(true);
                    m_export->setEnabled(true);
                    if (done && isVisible())
                    {
                        QMessageBox::information(this, windowTitle(),
                                                 (zh ? "已导出至 " : "Exported to ") + m_destination);
                        accept();
                    }
                });
        m_export->setEnabled(c->renderer && m_scene->layerCount() > 0);
    }

    // Keep the progress bar and Cancel action responsive while a private command runs.
    void HistoryExport::run(const QStringList &arguments)
    {
        QProcess process;
        QEventLoop loop;
        process.setProcessChannelMode(QProcess::MergedChannels);
        connect(this, &QDialog::rejected, &process, &QProcess::kill);
        connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
        process.start(desktopExecutable(), QStringList{"--worker"} + arguments);
        if (!process.waitForStarted())
        {
            throw std::runtime_error(process.errorString().toStdString());
        }
        if (process.state() != QProcess::NotRunning)
        {
            loop.exec();
        }
        if (!isVisible() || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        {
            throw std::runtime_error(kernelText(process.readAllStandardOutput()).toStdString());
        }
    }

    void HistoryExport::resizeEvent(QResizeEvent *event)
    {
        QDialog::resizeEvent(event);
        QTimer::singleShot(0, this, &HistoryExport::preview);
    }

    void HistoryExport::preview()
    {
        const auto c = m_camera.get();
        if (!isVisible() || !m_tabs->isEnabled() || m_tabs->currentIndex() != 0 || !c->renderer || !showFrame)
        {
            return;
        }
        const auto error = showFrame(last());
        m_error->setText(error);
        m_error->setVisible(!error.isEmpty());
        if (!error.isEmpty())
        {
            m_preview->clear();
            return;
        }
        c->renderer->ResetCameraClippingRange();
        c->sync();
        const auto area = m_preview->parentWidget()->rect();
        const auto margins = m_preview->contentsMargins();
        const auto size = dimensions().scaled(area.marginsRemoved(margins).size(), Qt::KeepAspectRatio);
        auto box = QRect(QPoint(), size).marginsAdded(margins);
        box.moveCenter(area.center());
        m_preview->setGeometry(box);
        auto image = capture(size);
        if (transparent() && !image.isNull())
        {
            // The checkerboard is a preview aid and never enters the encoded frame.
            QPixmap tile(20, 20);
            tile.fill(QColor(206, 206, 206));
            QPainter painter(&tile);
            painter.fillRect(0, 0, 10, 10, Qt::white);
            painter.fillRect(10, 10, 10, 10, Qt::white);
            painter.end();
            QPainter composite(&image);
            composite.setCompositionMode(QPainter::CompositionMode_DestinationOver);
            composite.drawTiledPixmap(image.rect(), tile);
        }
        m_preview->setPixmap(QPixmap::fromImage(image));
    }

    bool HistoryExport::eventFilter(QObject *object, QEvent *event)
    {
        if (object != m_preview || !m_camera->renderer)
        {
            return false;
        }
        auto cam = m_camera->renderer->GetActiveCamera();
        if (event->type() == QEvent::Wheel)
        {
            cam->Zoom(std::pow(1.15, static_cast<QWheelEvent *>(event)->angleDelta().y() / 120.));
            preview();
            return true;
        }
        if (event->type() == QEvent::MouseButtonPress)
        {
            m_drag = static_cast<QMouseEvent *>(event)->position().toPoint();
        }
        if (event->type() == QEvent::MouseMove)
        {
            auto mouse = static_cast<QMouseEvent *>(event);
            auto delta = mouse->position().toPoint() - m_drag;
            m_drag += delta;
            if (mouse->modifiers() & Qt::ShiftModifier)
            {
                const auto m = cam->GetViewTransformMatrix();
                double p[3], f[3];
                double scale = 2 *
                               (cam->GetParallelProjection()
                                    ? cam->GetParallelScale()
                                    : cam->GetDistance() * tan(qDegreesToRadians(cam->GetViewAngle() / 2))) /
                               m_preview->height();
                for (int i = 0; i < 3; i++)
                {
                    double d = scale * (m->GetElement(1, i) * delta.y() - m->GetElement(0, i) * delta.x());
                    p[i] = cam->GetPosition()[i] + d;
                    f[i] = cam->GetFocalPoint()[i] + d;
                }
                cam->SetPosition(p);
                cam->SetFocalPoint(f);
            }
            else
            {
                cam->Azimuth(-delta.x() * .5);
                cam->Elevation(delta.y() * .5);
                cam->OrthogonalizeViewUp();
            }
            preview();
            return true;
        }
        return false;
    }
    void HistoryExport::inp(int step, int lastStep)
    {
        auto zh = m_chinese;
        auto page = new QWidget;
        auto form = new QFormLayout(page);
        m_tabs->addTab(page, "Abaqus INP");
        auto kind = new QComboBox;
        kind->setObjectName("inpKind");
        kind->addItems({zh ? "静力分析模型" : "Static analysis model", zh ? "仅部件网格" : "Part meshes only"});
        kind->setItemData(0, "job");
        kind->setItemData(1, "parts");
        auto iterations = new QComboBox;
        auto cases = new QComboBox;
        cases->setObjectName("inpCase");
        iterations->setObjectName("inpIteration");
        const auto folder = m_directory + "/log/femodel&results/";
        for (int i = 1; i <= lastStep; ++i)
        {
            auto path = folder + "femodel_" + QString::number(i) + ".tfea";
            if (QFile::exists(path))
            {
                iterations->addItem(QString::number(i), path);
            }
        }
        const auto initial = iterations->findText(QString::number(step));
        iterations->setCurrentIndex(initial < 0 ? iterations->count() - 1 : initial);
        form->addRow(zh ? "文件内容" : "File contents", kind);
        form->addRow(zh ? "迭代步" : "Iteration", iterations);
        form->addRow(zh ? "载荷工况" : "Load case", cases);
        auto nonlinear = new QCheckBox(zh ? "几何非线性（NLGEOM）" : "Geometric nonlinearity (NLGEOM)");
        nonlinear->setChecked(true);
        form->addRow(nonlinear);
        auto hint = new QLabel;
        hint->setWordWrap(true);
        form->addRow(hint);
        auto refresh = [=, this]
        {
            bool parts = kind->currentIndex();
            const auto selected = cases->currentText();
            cases->clear();
            cases->addItems(fea::savedCases(folder, iterations->currentText().toInt()));
            if (cases->findText(selected) >= 0)
            {
                cases->setCurrentText(selected);
            }
            form->setRowVisible(cases, !parts);
            form->setRowVisible(nonlinear, !parts);
            auto ok = iterations->count() && (parts || cases->count());
            hint->setText(
                !ok     ? (zh ? "该轮缺少已保存的有限元模型或工况结果。"
                              : "No saved model and load-case result are available for this iteration.")
                : parts ? (zh ? "按部件局部坐标导出节点、单元、集合和表面。导入 Abaqus/CAE 后可指定材料、装配和分析步。"
                              : "Export nodes, elements, sets and surfaces in part-local coordinates. Define "
                                "materials, the assembly and steps in Abaqus/CAE after import.")
                        : (zh ? "导出 Abaqus/Standard 静力分析输入文件，采用该轮求解前的网格及所选工况的载荷参数。"
                              : "Export an Abaqus/Standard static input deck using the undeformed iteration mesh and "
                                "the selected case loads."));
            if (m_tabs->currentWidget() == page)
            {
                m_export->setEnabled(ok);
            }
        };
        connect(kind, &QComboBox::currentIndexChanged, this, refresh);
        connect(iterations, &QComboBox::currentIndexChanged, this, refresh);
        connect(m_tabs, &QTabWidget::currentChanged, this,
                [=](int index)
                {
                    if (index == 2)
                    {
                        refresh();
                    }
                });
        refresh();
        m_inp = [=, this]
        {
            bool parts = kind->currentIndex();
            if (!iterations->count() || (!parts && !cases->count()))
            {
                return false;
            }
            auto path = FileDialog::getSaveFileName(this, windowTitle(),
                                                    m_directory + "/iteration_" + iterations->currentText() + "_" +
                                                        (parts ? "mesh" : cases->currentText()) + ".inp",
                                                    "Abaqus (*.inp)");
            if (path.isEmpty())
            {
                return false;
            }
            QStringList args{"inp", iterations->currentData().toString(), path,
                             parts ? "--parts" : cases->currentText()};
            if (!parts && !nonlinear->isChecked())
            {
                args << "--linear";
            }
            m_destination = path;
            run(args);
            return true;
        };
    }
    void HistoryExport::components(int step, int lastStep, const QStringList &initial)
    {
        const auto zh = m_chinese;
        auto page = new QWidget;
        auto layout = new QVBoxLayout(page);
        auto scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(page);
        m_tabs->addTab(scroll, zh ? "可更新组件" : "Design components");
        auto form = new QFormLayout;
        layout->addLayout(form);
        auto iteration = new QSpinBox;
        iteration->setRange(1, lastStep);
        iteration->setValue(step);
        auto component = new QComboBox;
        auto mode = new QComboBox;
        mode->setObjectName("componentMode");
        iteration->setObjectName("componentIteration");
        component->setObjectName("exportComponent");
        iteration->setKeyboardTracking(false);
        form->addRow(zh ? "迭代步" : "Iteration", iteration);
        form->addRow(zh ? "组件" : "Component", component);
        form->addRow(zh ? "导出内容" : "Output", mode);
        auto group = new QGroupBox(zh ? "曲面导出格式" : "Surface export formats");
        auto formats = new QFormLayout(group);
        form->addRow(group);
        auto voxel = new QDoubleSpinBox;
        auto cutoff = new QDoubleSpinBox;
        voxel->setDecimals(6);
        voxel->setRange(1e-6, 1e6);
        voxel->setValue(1);
        cutoff->setDecimals(6);
        cutoff->setRange(0, 1);
        cutoff->setSingleStep(.05);
        cutoff->setValue(.5);
        form->addRow(zh ? "体素尺寸（模型长度单位）" : "Voxel size (model length units)", voxel);
        form->addRow(zh ? "保留阈值（相对密度大于此值）" : "Keep relative density above", cutoff);
        connect(mode, &QComboBox::currentIndexChanged, this,
                [=](int i)
                {
                    form->setRowVisible(voxel, i == 1);
                    form->setRowVisible(cutoff, i == 1);
                });
        auto empty =
            new QLabel(zh ? "此任务的组件未定义导出项。" : "No component in this run declares an export item.");
        layout->addWidget(empty);
        layout->addStretch();
        const auto views = QDir(m_directory + "/log/views");
        auto load = [=, this]
        {
            auto selected = component->currentData(Qt::UserRole + 1).toStringList();
            if (selected.isEmpty())
            {
                selected = initial;
            }
            QSignalBlocker block(component);
            component->clear();
            QFile file(views.filePath(QString("iteration_%1.vtm").arg(iteration->value(), 6, 10, QChar('0'))));
            if (!file.open(QIODevice::ReadOnly))
            {
                return;
            }
            QXmlStreamReader xml(&file);
            QStringList blocks;
            QVariantMap files;
            while (!xml.atEnd())
            {
                xml.readNext();
                if (xml.isStartElement() && xml.name() == u"Block")
                {
                    blocks << xml.attributes().value("name").toString();
                }
                if (xml.isStartElement() && xml.name() == u"DataSet" && blocks.size() == 3)
                {
                    files[xml.attributes().value("name").toString()] =
                        views.filePath(xml.attributes().value("file").toString());
                }
                if (xml.isEndElement() && xml.name() == u"Block" && !blocks.isEmpty())
                {
                    if (blocks.size() == 3)
                    {
                        if (files.contains("surface_0") || files.value("mesh_0").toString().endsWith(".vti"))
                        {
                            files["name"] = blocks[1];
                            const auto label =
                                blocks[0] == "Part" ? (zh ? "几何：" : "Geometry: ") : (zh ? "材料：" : "Materials: ");
                            component->addItem(label + blocks[1] + " [" + blocks[2] + "]", files);
                            const auto path = blocks.mid(0, 2);
                            const int row = component->count() - 1;
                            component->setItemData(row, path, Qt::UserRole + 1);
                            if (path == selected)
                            {
                                component->setCurrentIndex(row);
                            }
                        }
                        files.clear();
                    }
                    blocks.removeLast();
                }
            }
        };
        auto refresh = [=, this]
        {
            const auto previousMode = mode->currentData();
            QStringList previousFormats;
            while (formats->rowCount())
            {
                auto *choice = qobject_cast<QComboBox *>(formats->itemAt(0, QFormLayout::FieldRole)->widget());
                previousFormats.append(choice->currentData().toString());
                formats->removeRow(0);
            }
            const ComponentExport selection{m_directory, iteration->value(), component->currentData().toMap(), {}};
            const auto material = selection.files.contains("mesh_0");
            mode->clear();
            mode->addItem(material ? (zh ? "材料密度场（VTI）" : "Material density field (VTI)")
                                   : (zh ? "全部曲面" : "All surfaces"));
            mode->setItemData(0, material ? "density_field" : "all_surfaces");
            if (material)
            {
                mode->addItem(zh ? "体素表面（OBJ）" : "Voxel surface (OBJ)", "voxel_obj");
            }
            mode->setCurrentIndex(std::max(0, mode->findData(previousMode)));
            form->setRowVisible(mode, material);
            for (int i = 0; selection.files.contains("surface_" + QString::number(i)); ++i)
            {
                auto choice = new QComboBox;
                const auto path = selection.surfaceCheckpoint(i);
                const auto bsp = path.endsWith(".npz");
                const auto kind = path.isEmpty() ? "MeshSurface" : bsp ? "BspSurface" : "CPGEOSurface";
                if (!bsp)
                {
                    choice->addItem("STL", "stl");
                }
                if (!path.isEmpty())
                {
                    choice->addItem("STEP", "stp");
                }
                choice->setCurrentIndex(std::max(0, choice->findData(previousFormats.value(i))));
                choice->setEnabled(choice->count() > 1);
                formats->addRow(QString("surface_%1 [%2]").arg(i).arg(kind), choice);
            }
            group->setVisible(formats->rowCount() > 0);
            empty->setVisible(!component->count());
            if (m_tabs->currentWidget() == scroll)
            {
                m_export->setEnabled(component->count());
            }
        };
        connect(component, &QComboBox::currentIndexChanged, this, refresh);
        auto update = [=]
        {
            load();
            refresh();
        };
        connect(iteration, &QSpinBox::valueChanged, this, update);
        connect(m_tabs, &QTabWidget::currentChanged, this,
                [=](int index)
                {
                    if (index == 1)
                    {
                        update();
                    }
                });
        m_components = [=, this]
        {
            if (!component->count())
            {
                return false;
            }
            auto files = component->currentData().toMap();
            auto name = files.value("name").toString();
            name.replace('/', '_').replace('\\', '_').replace(':', '_');
            if (name == "." || name == ".." || name.isEmpty())
            {
                throw std::invalid_argument("Invalid component name");
            }
            m_destination = FileDialog::getSaveDirectory(
                this, windowTitle(), QDir(m_directory).filePath(name + "_" + QString::number(iteration->value())));
            if (m_destination.isEmpty())
            {
                return false;
            }
            if (QFileInfo::exists(m_destination) &&
                QMessageBox::question(
                    this, windowTitle(),
                    QString(zh ? "目录“%1”已存在。是否覆盖其中同名的导出文件？"
                               : "Directory “%1” already exists. Overwrite export files with the same names?")
                        .arg(m_destination)) != QMessageBox::Yes)
            {
                return false;
            }
            ComponentExport selection{m_directory, iteration->value(), files, {}};
            if (mode->currentData() == "voxel_obj")
            {
                selection.voxelSize = voxel->value();
                selection.threshold = cutoff->value();
            }
            for (int i = 0; i < formats->rowCount(); ++i)
            {
                auto choice = static_cast<QComboBox *>(formats->itemAt(i, QFormLayout::FieldRole)->widget());
                selection.formats.append(choice->currentData().toString());
            }
            selection.write(QDir(m_destination).filePath(name), [this](const QStringList &args) { run(args); });
            return true;
        };
    }
}
