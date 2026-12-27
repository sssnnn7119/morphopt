#include "definition_quickstart.h"
#include "../model/quickstart.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QStyle>
#include "widgets/file_dialogs.h"
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QMap>
#include <functional>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVector3D>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace morphopt::gui
{
    namespace
    {
        /// Project the draft, including cavities, in the original isometric view.
        class InitialDesignPreview final : public QWidget
        {
            struct Face
            {
                float depth;
                QPolygonF points;
                QColor color;
            };
            static QPointF project(const QVector3D &v)
            {
                return {(v.x() - v.y()) / std::sqrt(2.), (v.x() + v.y() - 2. * v.z()) / std::sqrt(6.)};
            }

        public:
            QJsonObject options;
            QList<definition::Cavity> cavities;
            bool chinese = true;

            void paintEvent(QPaintEvent *) override
            {
                const bool dark = palette().window().color().lightness() < 128;
                const QColor text(dark ? "#b4c5db" : "#000000");
                const QColor body(dark ? "#417ba4" : "#71899a");
                QPainter painter(this);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.fillRect(rect(), QColor(dark ? "#17212e" : "#ffffff"));
                painter.setPen(text);
                painter.drawText(16, 25, chinese ? "初始设计 · 正等轴测投影" : "Initial design · Isometric projection");
                const bool shape = options["method"] == "shapeopt";
                const double length = options["length"].toDouble();
                const double radius = options["radius"].toDouble();
                QList<Face> faces;
                const auto triangle = [&](QVector3D a, QVector3D b, QVector3D c, QColor color, int alpha)
                {
                    const auto normal = QVector3D::normal(a, b, c);
                    const auto light = std::abs(QVector3D::dotProduct(normal, QVector3D(1, -1, 2).normalized()));
                    auto shade = color.lighter(int(100 * (.65 + .35 * light)));
                    shade.setAlpha(alpha);
                    const auto z = a + b + c;
                    faces.append({z.x() + z.y() + z.z(), QPolygonF{project(a), project(b), project(c)}, shade});
                };
                const auto cylinder = [&](const definition::Cavity &c, QColor color, bool exterior)
                {
                    const int n = exterior ? 32 : c.sphere ? 20 : 24;
                    const int m = c.sphere ? 15 : 1;
                    const int alpha = exterior ? 48 : 210;
                    const auto point = [&](int i, int j)
                    {
                        const double theta = 2. * std::numbers::pi * i / n,
                                     phi = std::numbers::pi * (double(j) / m - .5);
                        const double r = c.sphere ? c.radius * std::cos(phi) : c.radius;
                        return QVector3D(c.x + r * std::cos(theta), c.y + r * std::sin(theta),
                                         c.z + (c.sphere ? c.length * .5 + c.radius * std::sin(phi) : j * c.length));
                    };
                    for (int i = 0; i < n; ++i)
                    {
                        for (int j = 0; j < m; ++j)
                        {
                            triangle(point(i, j), point(i + 1, j), point(i + 1, j + 1), color, alpha);
                            triangle(point(i, j), point(i + 1, j + 1), point(i, j + 1), color, alpha);
                        }
                        if (!c.sphere && i > 0 && i < n - 1)
                        {
                            for (int side : {0, 1})
                            {
                                triangle(point(0, side), point(i, side), point(i + 1, side), color, alpha);
                            }
                        }
                    }
                };
                if (shape)
                {
                    cylinder({0, 0, 0., 0., 0., radius, length, false}, body, true);
                    constexpr QRgb colors[] = {0x69ddd0, 0xf4bb69, 0xa6a0ef, 0xf596af};
                    constexpr QRgb light[] = {0x39a9a3, 0xc99b54, 0x9280bd, 0xc27998};
                    for (const auto &c : cavities)
                    {
                        cylinder(c, QColor::fromRgb((dark ? colors : light)[c.layer % 4]), false);
                    }
                }
                else if (!options.isEmpty())
                {
                    QVector3D v[8];
                    for (int i = 0; i < 8; ++i)
                    {
                        v[i] = QVector3D((i & 1) ? length : 0., (i & 2) ? options["height"].toDouble() : 0.,
                                         (i & 4) ? options["depth"].toDouble() : 0.);
                    }
                    for (int side : {1, 2, 4})
                    {
                        int a = side == 4 ? 1 : side * 2, b = 7 - side - a;
                        for (int k : {0, side})
                        {
                            triangle(v[k], v[k + a], v[k + b], body, 210);
                            triangle(v[k + a], v[k + b], v[k + a + b], body, 210);
                        }
                    }
                }
                if (!faces.empty())
                {
                    std::stable_sort(faces.begin(), faces.end(),
                                     [](const auto &a, const auto &b) { return a.depth < b.depth; });
                    QRectF bounds;
                    for (const auto &face : faces)
                    {
                        bounds |= face.points.boundingRect();
                    }
                    const double scale = std::min((width() - 80) / std::max(1., bounds.width()),
                                                  (height() - 110) / std::max(1., bounds.height()));
                    const QPointF offset = QPointF(width() * .5, height() * .5) - bounds.center() * scale;
                    painter.setPen(Qt::NoPen);
                    for (auto &face : faces)
                    {
                        painter.setBrush(face.color);
                        for (auto &point : face.points)
                        {
                            point = point * scale + offset;
                        }
                        painter.drawPolygon(face.points);
                    }
                    if (shape)
                    {
                        painter.setPen(QPen(QColor(dark ? "#94acc4" : "#606a74"), 1));
                        painter.setBrush(Qt::NoBrush);
                        for (double side : {-radius, radius})
                        {
                            painter.drawLine(offset + QPointF(side, 0) * scale,
                                             offset + QPointF(side, -2. * length / std::sqrt(6.)) * scale);
                        }
                        for (double z : {0., length})
                        {
                            QPolygonF ring;
                            for (int i = 0; i <= 48; ++i)
                            {
                                const double a = 2. * std::numbers::pi * i / 48;
                                ring << offset +
                                            scale * project(QVector3D(radius * std::cos(a), radius * std::sin(a), z));
                            }
                            painter.drawPolyline(ring);
                        }
                    }
                }
                constexpr QRgb axes[] = {0xf18b85, 0x79d795, 0x85bafa};
                constexpr QRgb lightAxes[] = {0xdf624f, 0x53a76a, 0x518bd4};
                const QPointF origin(48, height() - 58);
                for (int i = 0; i < 3; ++i)
                {
                    const auto end = origin + 30. * project(QVector3D(i == 0, i == 1, i == 2));
                    painter.setPen(QPen(QColor::fromRgb((dark ? axes : lightAxes)[i]), 2));
                    painter.drawLine(origin, end);
                    painter.drawText(end + QPointF(3, -3), QString("XYZ").mid(i, 1));
                }
                if (!options.isEmpty())
                {
                    painter.setPen(text);
                    QString caption = QString(chinese ? "长度 %1 mm" : "Length %1 mm").arg(length);
                    if (shape)
                    {
                        caption += QString(chinese ? " · %1 层 · %2 气腔" : " · %1 layers · %2 cavities")
                                       .arg(options["layers"].toArray().size())
                                       .arg(cavities.size());
                    }
                    painter.drawText(QRectF(85, height() - 42, width() - 95, 36), Qt::AlignCenter | Qt::TextWordWrap,
                                     caption);
                }
            }
        };

        class QuickstartDialog final : public QDialog
        {
        public:
            QuickstartDialog(QWidget *parent, bool chinese, const QJsonObject &initial)
                : QDialog(parent), m_chinese(chinese)
            {
                setWindowTitle(t("Quickstart", "快速开始 · Quickstart"));
                resize(1250, 850);
                auto *outer = new QVBoxLayout(this);
                auto *title = new QLabel(t("Start with the motion you want", "从想实现的运动开始"));
                title->setProperty("textRole", "dialogTitle");
                outer->addWidget(title);
                auto *caption =
                    new QLabel(t("Describe the starting structure and goal to create an editable optimization problem.",
                                 "描述初始结构和目标，自动生成可继续编辑的优化问题。"));
                caption->setWordWrap(true);
                outer->addWidget(caption);
                auto *columns = new QHBoxLayout;
                auto *content = new QWidget;
                auto *left = new QVBoxLayout(content);
                left->setContentsMargins(0, 0, 12, 0);
                auto group = [&](QString text)
                {
                    auto *box = new QGroupBox(text);
                    left->addWidget(box);
                    return new QFormLayout(box);
                };
                auto *task = group(t("1 · Choose a design task", "1 · 选择设计任务"));
                m_method = new QComboBox;
                m_method->setObjectName("method");
                m_method->addItem(t("Shape optimization", "形状优化"), "shapeopt");
                m_method->addItem(t("Topology optimization", "拓扑优化"), "simp");
                m_method->setCurrentIndex(initial["method"] == "simp" ? 1 : 0);
                task->addRow(t("Optimization method", "优化方式"), m_method);
                m_geometry = group(t("2 · Define geometry", "2 · 定义几何"));
                static const QHash<QString, QPair<double, double>> limits{
                    {"length", {5, 1000}},    {"total_length", {5, 1e12}},
                    {"radius", {1, 200}},     {"wall", {.2, 30}},
                    {"height", {1, 300}},     {"depth", {1, 100}},
                    {"mesh_size", {.2, 10}},  {"mu", {.001, 1000}},
                    {"kappa", {.001, 10000}}, {"volume_fraction", {.05, .95}}};
                auto number = [&](QFormLayout *form, QString key, QString text, double value, int decimals = 1)
                {
                    auto *spin = new QDoubleSpinBox;
                    spin->setObjectName(key);
                    spin->setDecimals(decimals);
                    spin->setRange(limits[key].first, limits[key].second);
                    spin->setSingleStep(key.contains("length") ? 5. : .1);
                    spin->setValue(key == "length" && !simp() ? value : initial[key].toDouble(value));
                    spin->setKeyboardTracking(false);
                    form->addRow(text, spin);
                    m_values.insert(key, spin);
                    connect(spin, &QDoubleSpinBox::valueChanged, this,
                            [this, key](double value)
                            {
                                if (m_busy)
                                {
                                    return;
                                }
                                if (key == "total_length")
                                {
                                    double total = 0.;
                                    for (int i = 0; i < m_layers->rowCount(); ++i)
                                    {
                                        const double length = m_layers->item(i, 0)->text().toDouble();
                                        if (!std::isfinite(length) || length <= 0.)
                                        {
                                            refresh();
                                            return;
                                        }
                                        total += length;
                                    }
                                    if (total > 0.)
                                    {
                                        const QSignalBlocker block(m_layers);
                                        for (int i = 0; i < m_layers->rowCount(); ++i)
                                        {
                                            auto *item = m_layers->item(i, 0);
                                            item->setText(QString::number(item->text().toDouble() * value / total, 'g', 15));
                                        }
                                    }
                                }
                                refresh();
                            });
                    return spin;
                };
                number(m_geometry, "length", t("Domain length (mm)", "设计域长度 (mm)"), 40.);
                number(m_geometry, "total_length", t("Total length (mm)", "总长度 (mm)"), 80.);
                number(m_geometry, "radius", t("Body radius (mm)", "外半径 (mm)"), 10.);
                m_layersLabel = new QLabel(t("Serial layers / parallel cavities", "串联层 / 层内并联气腔"));
                m_geometry->addRow(m_layersLabel);
                m_layerPane = new QWidget;
                m_geometry->addRow(m_layerPane);
                auto *layerBox = new QVBoxLayout(m_layerPane);
                layerBox->setContentsMargins(0, 0, 0, 0);
                auto *buttons = new QHBoxLayout;
                layerBox->addLayout(buttons);
                buttons->addWidget(new QLabel);
                buttons->addStretch();
                m_up = action(buttons, "↑", [this] { moveLayer(-1); });
                m_down = action(buttons, "↓", [this] { moveLayer(1); });
                m_up->setFixedWidth(32);
                m_down->setFixedWidth(32);
                m_removeLayer = action(
                    buttons, t("Delete", "删除"),
                    [this]
                    {
                        const int row = m_layers->currentRow();
                        if (row < 0 || m_layers->rowCount() < 2)
                        {
                            return;
                        }
                        m_busy = true;
                        m_layers->removeRow(row);
                        m_layers->setCurrentCell(std::min(row, m_layers->rowCount() - 1), 0);
                        m_busy = false;
                        refresh();
                    },
                    true);
                m_addLayer = action(buttons, t("Add", "添加"), [this] { addLayer({}); });
                auto *hint = new QLabel(t("Layers run from base to tip along Z; equal channel numbers share pressure.",
                                          "沿 Z 轴从底部到末端排列各层；相同压力通道共用压力。"));
                hint->setWordWrap(true);
                layerBox->addWidget(hint);
                m_layers = new QTableWidget(0, 8);
                m_layers->setObjectName("layers");
                m_layers->setHorizontalHeaderLabels({t("Length mm", "层长 mm"), t("Cavities", "并联气腔数"),
                                                     t("Arrangement", "截面排布"), t("Radius mm", "气腔半径 mm"),
                                                     t("Center mm", "中心半径 mm"), t("Shape", "初始形状"),
                                                     t("Phase °", "相位 °"), t("Channels", "压力通道")});
                m_layers->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
                m_layers->horizontalHeader()->setStretchLastSection(true);
                m_layers->setSelectionBehavior(QAbstractItemView::SelectRows);
                m_layers->setMinimumHeight(155);
                layerBox->addWidget(m_layers);
                connect(m_layers, &QTableWidget::cellChanged, this,
                        [this](int row, int column)
                        {
                            if (m_busy)
                            {
                                return;
                            }
                            if (column == 1)
                            {
                                const int cavities = m_layers->item(row, column)->text().toInt();
                                if (cavities >= 1 && cavities <= 8)
                                {
                                    setChannels(row, channelValues(row));
                                }
                            }
                            refresh();
                        });
                connect(m_layers, &QTableWidget::currentCellChanged, this, [this] { refresh(); });
                for (const QJsonValue layer : initial["layers"].toArray())
                {
                    addLayer(layer.toObject());
                }
                if (!m_layers->rowCount())
                {
                    addLayer({});
                }
                number(m_geometry, "wall", t("Minimum wall (mm)", "最小壁厚 (mm)"), 2.);
                number(m_geometry, "height", t("Domain height (mm)", "设计域高度 (mm)"), 16.);
                number(m_geometry, "depth", t("Domain depth (mm)", "设计域厚度 (mm)"), 8.);
                number(m_geometry, "mesh_size", t("Mesh size (mm)", "网格尺寸 (mm)"), 1.4);
                m_outer = new QCheckBox;
                m_outer->setChecked(initial["optimize_outer"].toBool(true));
                m_geometry->addRow(t("Optimize inner and outer profiles (on by default)", "优化内外轮廓（默认开启）"),
                                   m_outer);
                connect(m_outer, &QCheckBox::toggled, this, [this] { refresh(); });
                auto *material = group(t("3 · Material properties", "3 · 材料参数"));
                number(material, "mu", t("Shear modulus μ (MPa)", "剪切模量 μ (MPa)"), simp() ? 10. : .482, 3);
                number(material, "kappa", t("Bulk modulus κ (MPa)", "体积模量 κ (MPa)"), simp() ? 100. : 4.8, 3);

                auto *goals = new QGroupBox(t("4 · Define objectives", "4 · 定义目标函数"));
                left->addWidget(goals);
                auto *goalsLayout = new QVBoxLayout(goals);
                auto *actions = new QHBoxLayout;
                actions->addWidget(new QLabel);
                actions->addStretch();
                m_removeGoal = action(
                    actions, t("Delete", "删除"),
                    [this]
                    {
                        m_busy = true;
                        delete m_goals->takeItem(m_goals->currentRow());
                        m_busy = false;
                        loadGoal();
                        refresh();
                    },
                    true);
                m_addGoal = action(actions, t("Add", "添加"),
                                   [this]
                                   {
                                       addGoal({});
                                       loadGoal();
                                       refresh();
                                   });
                goalsLayout->addLayout(actions);
                m_goals = new QListWidget;
                m_goals->setMinimumHeight(74);
                m_goals->setMaximumHeight(125);
                m_goals->setObjectName("objectives");
                goalsLayout->addWidget(m_goals);
                m_detail = new QWidget;
                goalsLayout->addWidget(m_detail);
                connect(m_goals, &QListWidget::currentRowChanged, this,
                        [this]
                        {
                            if (!m_busy)
                            {
                                loadGoal();
                            }
                        });

                m_output = group(t("5 · Solve and output", "5 · 求解与输出"));
                auto *fraction = number(m_output, "volume_fraction", t("Material fraction", "材料占比"), .4, 2);
                fraction->setSingleStep(.05);
                m_name = new QLineEdit(initial["label"].toString("Quickstart"));
                m_folder = new QLineEdit(initial["result_folder"].toString(".results/"));
                m_output->addRow(t("Task name", "任务名称"), m_name);
                m_output->addRow(t("Result folder", "结果目录"), m_folder);
                connect(m_name, &QLineEdit::textChanged, this, [this] { refresh(); });
                connect(m_folder, &QLineEdit::textChanged, this, [this] { refresh(); });
                auto *browse = new QPushButton(t("Choose output folder…", "选择结果目录…"));
                m_output->addRow("", browse);
                connect(browse, &QPushButton::clicked, this,
                        [this]
                        {
                            auto path = FileDialog::getExistingDirectory(this, t("Output folder", "结果目录"),
                                                                         m_folder->text());
                            if (!path.isEmpty())
                            {
                                m_folder->setText(path);
                            }
                        });
                left->addStretch();
                auto *scroll = new QScrollArea;
                scroll->setWidgetResizable(true);
                scroll->setWidget(content);
                scroll->setMinimumWidth(475);
                columns->addWidget(scroll, 3);
                auto *right = new QVBoxLayout;
                m_preview = new InitialDesignPreview;
                m_preview->setMinimumSize(300, 350);
                m_preview->chinese = m_chinese;
                right->addWidget(m_preview);
                m_summary = new QLabel;
                m_summary->setWordWrap(true);
                m_summary->setAlignment(Qt::AlignTop);
                right->addWidget(m_summary);
                m_error = new QLabel;
                m_error->setWordWrap(true);
                m_error->setProperty("textRole", "error");
                right->addWidget(m_error);
                right->addStretch();
                columns->addLayout(right, 2);
                outer->addLayout(columns, 1);
                auto *box = new QDialogButtonBox(QDialogButtonBox::Cancel);
                box->button(QDialogButtonBox::Cancel)->setText(t("Cancel", "取消"));
                m_create = box->addButton(t("Create and edit", "生成并编辑"), QDialogButtonBox::AcceptRole);
                m_create->setDefault(true);
                m_create->setObjectName("create");
                m_create->setProperty("actionRole", "primary");
                m_create->setProperty("buttonLayout", "prominent");
                m_create->style()->unpolish(m_create);
                m_create->style()->polish(m_create);
                outer->addWidget(box);
                connect(box, &QDialogButtonBox::accepted, this,
                        [this]
                        {
                            for (auto *spin : findChildren<QAbstractSpinBox *>())
                            {
                                if (spin->isVisible())
                                {
                                    spin->interpretText();
                                }
                            }
                            refresh();
                            if (!this->task.isEmpty())
                            {
                                accept();
                            }
                        });
                connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
                connect(m_method, &QComboBox::currentIndexChanged, this, [this] { changeMethod(); });
                changeMethod(initial["objectives"].toArray(), true);
            }

            QJsonObject task;

        private:
            bool m_chinese;
            bool m_busy = true;
            QFormLayout *m_geometry, *m_output;
            QComboBox *m_method;
            QMap<QString, QDoubleSpinBox *> m_values;
            QLineEdit *m_name, *m_folder;
            QCheckBox *m_outer;
            QLabel *m_layersLabel, *m_summary, *m_error;
            QWidget *m_layerPane, *m_detail;
            QTableWidget *m_layers;
            QListWidget *m_goals;
            QPushButton *m_create;
            QToolButton *m_up, *m_down, *m_removeLayer, *m_addLayer, *m_removeGoal, *m_addGoal;
            InitialDesignPreview *m_preview;
            QMap<int, QStringList> m_members;

            QString t(const char *en, const char *zh) const { return QString::fromUtf8(m_chinese ? zh : en); }
            bool simp() const { return m_method->currentIndex() == 1; }

            QToolButton *action(QHBoxLayout *row, const QString &label, const std::function<void()> &slot,
                                bool danger = false)
            {
                auto *button = new QToolButton;
                button->setText(label);
                button->setFixedHeight(30);
                button->setProperty("actionRole", danger ? "danger" : "secondary");
                row->addWidget(button);
                connect(button, &QToolButton::clicked, this, slot);
                return button;
            }

            void changeMethod(const QJsonArray &goals = {}, bool first = false)
            {
                m_busy = true;
                const auto mu = m_values["mu"]->value();
                const auto kappa = m_values["kappa"]->value();
                if (!first && ((mu == .482 && kappa == 4.8) || (mu == 10. && kappa == 100.)))
                {
                    m_values["mu"]->setValue(simp() ? 10. : .482);
                    m_values["kappa"]->setValue(simp() ? 100. : 4.8);
                }
                for (auto key : {"length", "height", "depth"})
                {
                    m_geometry->setRowVisible(m_values[key], simp());
                }
                for (auto key : {"total_length", "radius", "wall"})
                {
                    m_geometry->setRowVisible(m_values[key], !simp());
                }
                m_geometry->setRowVisible(m_outer, !simp());
                m_geometry->setRowVisible(m_layersLabel, !simp());
                m_geometry->setRowVisible(m_layerPane, !simp());
                m_output->setRowVisible(m_values["volume_fraction"], simp());
                if (first)
                {
                    for (const QJsonValue goal : goals)
                    {
                        addGoal(goal.toObject());
                    }
                    if (!m_goals->count())
                    {
                        addGoal({});
                    }
                    m_goals->setCurrentRow(0);
                }
                else
                {
                    // Switching model families retains all configured terms and their values.
                    for (int i = 0; i < m_goals->count(); ++i)
                    {
                        auto *entry = m_goals->item(i);
                        auto goal = entry->data(Qt::UserRole).toJsonObject();
                        const auto kind = goal["kind"].toString();
                        if (simp() && kind != "bend" && kind != "stiffness")
                        {
                            goal["kind"] = "stiffness";
                        }
                        if (!simp() && kind == "stiffness")
                        {
                            goal["kind"] = "bend";
                        }
                        entry->setData(Qt::UserRole, goal);
                    }
                }
                m_busy = false;
                refresh();
                loadGoal();
            }

            void addLayer(const QJsonObject &layer)
            {
                const bool previous = m_busy;
                m_busy = true;
                int row = m_layers->rowCount();
                m_layers->insertRow(row);
                auto item = [&](int col, const QString &key, double value)
                { m_layers->setItem(row, col, new QTableWidgetItem(QString::number(layer[key].toDouble(value)))); };
                item(0, "length", row == 0 ? 80 : 40);
                item(1, "chambers", 2);
                item(3, "radius", 2);
                item(4, "center_radius", 5);
                item(6, "phase_degrees", 180);
                for (int col : {2, 5})
                {
                    auto *combo = new QComboBox;
                    combo->addItem(col == 2 ? t("Ring", "周向") : t("Cylinder", "圆柱"),
                                   col == 2 ? "ring" : "cylinder");
                    combo->addItem(col == 2 ? t("Line", "并排") : t("Sphere", "球形"), col == 2 ? "line" : "sphere");
                    combo->setCurrentIndex(
                        std::max(0, combo->findData(layer[col == 2 ? "arrangement" : "shape"].toString())));
                    m_layers->setCellWidget(row, col, combo);
                    connect(combo, &QComboBox::currentIndexChanged, this, [this] { refresh(); });
                }
                setChannels(row, layer["pressure_channels"].toArray());
                if (!previous)
                {
                    m_layers->setCurrentCell(row, 0);
                }
                m_busy = previous;
                refresh();
            }

            void setChannels(int row, const QJsonArray &values)
            {
                auto *cell = new QWidget;
                auto *line = new QGridLayout(cell);
                line->setContentsMargins(0, 0, 0, 0);
                const auto count = std::clamp(m_layers->item(row, 1)->text().toInt(), 1, 8);
                for (int i = 0; i < count; ++i)
                {
                    auto *input = new QLineEdit(QString::number(i < values.size() ? values.at(i).toInt() : i + 1));
                    input->setMinimumWidth(64);
                    input->setObjectName("channel" + QString::number(i));
                    auto *host = new QWidget;
                    auto *column = new QVBoxLayout(host);
                    column->setContentsMargins(0, 0, 0, 0);
                    column->addWidget(new QLabel(t("Cavity channel", "气腔通道") + " " + QString::number(i)));
                    column->addWidget(input);
                    line->addWidget(host, i / 3, i % 3);
                    line->setColumnStretch(i % 3, 1);
                    connect(input, &QLineEdit::textEdited, this, [this] { refresh(); });
                }
                m_layers->setCellWidget(row, 7, cell);
                m_layers->resizeRowsToContents();
            }

            QJsonArray channelValues(int row) const
            {
                QJsonArray result;
                for (auto *line : m_layers->cellWidget(row, 7)->findChildren<QLineEdit *>())
                {
                    result.append(line->text().toInt());
                }
                return result;
            }

            void moveLayer(int delta)
            {
                const int row = m_layers->currentRow(), next = row + delta;
                if (row < 0 || next < 0 || next >= m_layers->rowCount())
                {
                    return;
                }
                m_busy = true;
                for (int col : {0, 1, 3, 4, 6})
                {
                    auto *a = m_layers->item(row, col), *b = m_layers->item(next, col);
                    auto text = a->text();
                    a->setText(b->text());
                    b->setText(text);
                }
                for (int col : {2, 5})
                {
                    auto *a = qobject_cast<QComboBox *>(m_layers->cellWidget(row, col)),
                         *b = qobject_cast<QComboBox *>(m_layers->cellWidget(next, col));
                    auto index = a->currentIndex();
                    a->setCurrentIndex(b->currentIndex());
                    b->setCurrentIndex(index);
                }
                auto channels = channelValues(row);
                setChannels(row, channelValues(next));
                setChannels(next, channels);
                m_layers->setCurrentCell(next, 0);
                m_busy = false;
                refresh();
            }

            QString goalLabel(const QString &kind) const
            {
                if (kind == "bend")
                {
                    return simp() ? t("Target tip deflection", "末端目标挠度") : t("Tip bending", "末端弯曲");
                }
                if (kind == "twist")
                {
                    return t("Axial twisting", "轴向扭转");
                }
                if (kind == "extend")
                {
                    return t("Axial extension", "轴向伸长");
                }
                if (kind == "contact")
                {
                    return t("Contact gripping · target force", "接触夹持 · 目标力");
                }
                if (kind == "workspace_plane")
                {
                    return t("Planar position workspace · 2 DOF", "平面位置工作空间 · 2 自由度");
                }
                if (kind == "workspace_pose")
                {
                    return t("Planar pose workspace · 3 DOF", "平面位姿工作空间 · 3 自由度");
                }
                if (kind == "workspace_space")
                {
                    return t("Spatial position workspace · 3 DOF", "空间位置工作空间 · 3 自由度");
                }
                if (kind == "workspace_rotation")
                {
                    return t("Rotation workspace · 3 DOF", "旋转工作空间 · 3 自由度");
                }
                return t("Load-bearing stiffness", "承载刚度");
            }

            void addGoal(QJsonObject goal)
            {
                if (goal.isEmpty())
                {
                    goal = {{"kind", "bend"},
                            {"target", 20.},
                            {"weight", 1.},
                            {"force_n", 1.},
                            {"pressures_kpa", QJsonObject{{"1", 60.}, {"2", 0.}}},
                            {"workspace_pressure_kpa", 60.},
                            {"gauss_order", 3},
                            {"workspace_channels", QJsonArray{1, 2}}};
                }
                auto *entry = new QListWidgetItem;
                entry->setData(Qt::UserRole, goal);
                m_goals->addItem(entry);
                m_goals->setCurrentItem(entry);
            }

            static int workspaceSize(const QString &kind) { return kind == "workspace_plane" ? 2 : 3; }

            void syncWorkspaceChannels(QJsonObject &goal) const
            {
                const auto kind = goal["kind"].toString();
                if (!kind.startsWith("workspace_"))
                {
                    return;
                }
                const int required = workspaceSize(kind);
                QJsonArray channels;
                for (const auto id : goal.value("workspace_channels").toArray())
                {
                    if (m_members.contains(id.toInt()) && channels.size() < required)
                    {
                        channels.append(id);
                    }
                }
                for (int id : m_members.keys())
                {
                    if (channels.size() < required && !channels.contains(id))
                    {
                        channels.append(id);
                    }
                }
                goal["workspace_channels"] = channels;
            }

            void loadGoal()
            {
                auto *item = m_goals->currentItem();
                if (!item)
                {
                    m_detail->hide();
                    return;
                }
                const auto goal = item->data(Qt::UserRole).toJsonObject();
                const auto kind = goal["kind"].toString();
                auto *panel = new QWidget;
                auto *form = new QFormLayout(panel);
                auto *select = new QComboBox;
                select->setObjectName("objectiveKind");
                const QStringList kinds = simp() ? QStringList{"stiffness", "bend"} : QStringList{"bend",
                                                                                                  "contact",
                                                                                                  "extend",
                                                                                                  "twist",
                                                                                                  "workspace_plane",
                                                                                                  "workspace_pose",
                                                                                                  "workspace_rotation",
                                                                                                  "workspace_space"};
                for (auto key : kinds)
                {
                    select->addItem(goalLabel(key), key);
                }
                select->setCurrentIndex(std::max(0, select->findData(kind)));
                form->addRow(t("Objective type", "目标类型"), select);
                connect(select, &QComboBox::currentIndexChanged, this,
                        [this, select](int index)
                        {
                            auto *item = m_goals->currentItem();
                            auto goal = item->data(Qt::UserRole).toJsonObject();
                            const auto kind = select->itemData(index).toString();
                            goal["kind"] = kind;
                            if (kind.startsWith("workspace_"))
                            {
                                syncWorkspaceChannels(goal);
                                if (!goal.contains("gauss_order"))
                                {
                                    goal["gauss_order"] = 3;
                                }
                                if (!goal.contains("workspace_pressure_kpa"))
                                {
                                    goal["workspace_pressure_kpa"] = 60.;
                                }
                            }
                            item->setData(Qt::UserRole, goal);
                            loadGoal();
                            refresh();
                        });
                auto field =
                    [&](const QString &key, QString label, int digits, double low, double high, double fallback)
                {
                    auto *spin = new QDoubleSpinBox;
                    spin->setObjectName(key);
                    spin->setDecimals(digits);
                    spin->setRange(low, high);
                    if (key == "workspace_pressure_kpa")
                    {
                        spin->setSingleStep(5.);
                    }
                    spin->setValue(goal[key].toDouble(fallback));
                    spin->setKeyboardTracking(false);
                    form->addRow(label, spin);
                    connect(spin, &QDoubleSpinBox::valueChanged, this,
                            [this, key](double n)
                            {
                                auto *item = m_goals->currentItem();
                                if (!item)
                                {
                                    return;
                                }
                                auto goal = item->data(Qt::UserRole).toJsonObject();
                                goal[key] = n;
                                item->setData(Qt::UserRole, goal);
                                refresh();
                            });
                };
                field("weight", t("Weight", "权重"), 3, 0., 1000., 1.);
                const bool workspace = kind.startsWith("workspace_");
                if (!workspace && kind != "stiffness")
                {
                    field("target",
                          t("Target (%1)", "目标值 (%1)")
                              .arg(kind == "twist"     ? "°"
                                   : kind == "contact" ? "N"
                                                       : "mm"),
                          2, .001, 10000., 20.);
                }
                if (simp())
                {
                    field("force_n", t("Load · −Z (N)", "载荷力 · −Z (N)"), 2, .001, 1000., 1.);
                }
                else if (workspace)
                {
                    auto *inputs = new QWidget;
                    auto *column = new QVBoxLayout(inputs);
                    column->setContentsMargins(0, 0, 0, 0);
                    auto *hint = new QLabel(t("Select %1 independent inputs. Chambers on one channel move together.",
                                              "选择 %1 路独立压力；同一通道下的气腔联动。")
                                                .arg(workspaceSize(kind)));
                    hint->setWordWrap(true);
                    column->addWidget(hint);
                    auto *channels = new QListWidget;
                    channels->setObjectName("workspaceChannels");
                    column->addWidget(channels);
                    channels->setMaximumHeight(115);
                    const auto selected = goal["workspace_channels"].toArray();
                    for (auto channel : m_members.keys())
                    {
                        auto *entry = new QListWidgetItem(t("Channel %1 · chambers %2", "通道 %1 · 气腔 %2")
                                                              .arg(channel)
                                                              .arg(m_members[channel].join(", ")),
                                                          channels);
                        entry->setData(Qt::UserRole, channel);
                        entry->setCheckState(selected.contains(channel) ? Qt::Checked : Qt::Unchecked);
                    }
                    connect(channels, &QListWidget::itemChanged, this,
                            [this, channels](QListWidgetItem *changed)
                            {
                                auto *entry = m_goals->currentItem();
                                auto goal = entry->data(Qt::UserRole).toJsonObject();
                                QJsonArray active;
                                for (int i = 0; i < channels->count(); ++i)
                                {
                                    if (channels->item(i)->checkState() == Qt::Checked)
                                    {
                                        active.append(channels->item(i)->data(Qt::UserRole).toInt());
                                    }
                                }
                                if (active.size() > workspaceSize(goal["kind"].toString()))
                                {
                                    const QSignalBlocker block(channels);
                                    changed->setCheckState(Qt::Unchecked);
                                    return;
                                }
                                goal["workspace_channels"] = active;
                                entry->setData(Qt::UserRole, goal);
                                refresh();
                            });
                    form->addRow(t("Workspace drives", "工作空间驱动"), inputs);
                    field("workspace_pressure_kpa", t("Workspace max pressure (kPa)", "工作空间最大压力 (kPa)"), 1, .1,
                          1000., 60.);
                    auto *order = new QSpinBox;
                    order->setObjectName("gauss_order");
                    order->setRange(1, 8);
                    order->setValue(goal["gauss_order"].toInt(3));
                    order->setKeyboardTracking(false);
                    form->addRow(t("Boundary Gauss points / free axis", "边界高斯点数 / 自由方向"), order);
                    connect(order, &QSpinBox::valueChanged, this,
                            [this](int n)
                            {
                                auto *item = m_goals->currentItem();
                                auto goal = item->data(Qt::UserRole).toJsonObject();
                                goal["gauss_order"] = n;
                                item->setData(Qt::UserRole, goal);
                                refresh();
                            });
                    auto *note = new QLabel(t("Workspace has no manually selected load case; boundary integration "
                                              "cases are generated from the selected drives.",
                                              "工作空间不指定单点载荷工况；系统会按所选驱动自动生成边界积分工况。"));
                    note->setWordWrap(true);
                    form->addRow(note);
                }
                else
                {
                    auto *pressures = new QFormLayout;
                    form->addRow(t("Pressure load case", "压力载荷工况"), pressures);
                    for (int channel : m_members.keys())
                    {
                        const auto id = QString::number(channel);
                        auto *spin = new QDoubleSpinBox;
                        spin->setKeyboardTracking(false);
                        spin->setObjectName("pressure_" + id);
                        spin->setRange(0., 1000.);
                        spin->setDecimals(1);
                        spin->setSingleStep(5.);
                        spin->setSuffix(" kPa");
                        spin->setValue(goal["pressures_kpa"][id].toDouble());
                        pressures->addRow(t("Channel %1 · chambers %2", "通道 %1 · 气腔 %2")
                                              .arg(channel)
                                              .arg(m_members[channel].join(", ")),
                                          spin);
                        connect(spin, &QDoubleSpinBox::valueChanged, this,
                                [this, id](double pressure)
                                {
                                    auto *entry = m_goals->currentItem();
                                    if (!entry)
                                    {
                                        return;
                                    }
                                    auto goal = entry->data(Qt::UserRole).toJsonObject();
                                    auto values = goal.value("pressures_kpa").toObject();
                                    values[id] = pressure;
                                    goal["pressures_kpa"] = values;
                                    entry->setData(Qt::UserRole, goal);
                                    refresh();
                                });
                    }
                }
                auto *layout = m_detail->parentWidget()->layout();
                delete layout->replaceWidget(m_detail, panel);
                m_detail->hide();
                m_detail->deleteLater();
                m_detail = panel;
                panel->show();
            }

            void refresh()
            {
                if (m_busy)
                {
                    return;
                }
                m_busy = true;
                task = {};
                m_create->setEnabled(false);
                m_up->setEnabled(m_layers->currentRow() > 0);
                m_down->setEnabled(m_layers->currentRow() >= 0 && m_layers->currentRow() + 1 < m_layers->rowCount());
                m_removeLayer->setEnabled(m_layers->currentRow() >= 0 && m_layers->rowCount() > 1);
                m_addLayer->setEnabled(m_layers->rowCount() < 8);
                m_removeGoal->setEnabled(m_goals->count() > 0);
                m_addGoal->setEnabled(m_goals->count() < 8);
                try
                {
                    QJsonObject options{{"method", m_method->currentData().toString()},
                                        {"label", m_name->text().trimmed()},
                                        {"result_folder", m_folder->text().trimmed()},
                                        {"optimize_outer", m_outer->isChecked()}};
                    for (const auto &key : m_values.keys())
                    {
                        options[key] = m_values[key]->value();
                    }
                    QJsonArray layers;
                    double total = 0;
                    if (!simp())
                    {
                        for (int i = 0; i < m_layers->rowCount(); ++i)
                        {
                            auto number = [&](int j)
                            {
                                bool valid = false;
                                const double n = m_layers->item(i, j)->text().toDouble(&valid);
                                if (!valid || !std::isfinite(n))
                                {
                                    throw std::invalid_argument(
                                        t("Enter valid layer parameters and assign a pressure channel to each cavity.",
                                          "请输入有效的层参数，并分别设置每个气腔的压力通道。")
                                            .toStdString());
                                }
                                return n;
                            };
                            auto selected = [&](int col)
                            {
                                return qobject_cast<QComboBox *>(m_layers->cellWidget(i, col))
                                    ->currentData()
                                    .toString();
                            };
                            total += number(0);
                            layers.append(QJsonObject{{"length", number(0)},
                                                      {"chambers", number(1)},
                                                      {"arrangement", selected(2)},
                                                      {"radius", number(3)},
                                                      {"center_radius", number(4)},
                                                      {"shape", selected(5)},
                                                      {"phase_degrees", number(6)},
                                                      {"pressure_channels", channelValues(i)}});
                        }
                    }
                    options["layers"] = layers;
                    if (!simp())
                    {
                        options["length"] = total;
                        m_values["total_length"]->setValue(total);
                    }
                    m_preview->cavities = simp() ? QList<definition::Cavity>{} : definition::layout(options, m_chinese);
                    m_preview->options = options;
                    m_preview->update();
                    QMap<int, QStringList> members;
                    for (int i = 0; i < m_preview->cavities.size(); ++i)
                    {
                        members[m_preview->cavities.at(i).channel] << QString::number(i + 1);
                    }
                    if (members != m_members)
                    {
                        m_members = members;
                        for (int i = 0; i < m_goals->count(); ++i)
                        {
                            auto *entry = m_goals->item(i);
                            auto goal = entry->data(Qt::UserRole).toJsonObject();
                            syncWorkspaceChannels(goal);
                            entry->setData(Qt::UserRole, goal);
                        }
                        loadGoal();
                    }
                    QStringList summary;
                    summary << "<h3>" + m_method->currentText() + "</h3>";
                    if (simp())
                    {
                        summary << t("Geometry: %1 × %2 × %3 mm · material fraction %4%",
                                     "几何：%1 × %2 × %3 mm · 材料占比 %4%")
                                       .arg(options["length"].toDouble())
                                       .arg(options["height"].toDouble())
                                       .arg(options["depth"].toDouble())
                                       .arg(100 * options["volume_fraction"].toDouble())
                                << t("Left end fixed; objective load cases act along −Z",
                                     "左端固定；目标对应的载荷沿 −Z");
                    }
                    else
                    {
                        summary << t("Geometry: %1 serial layers · %2 cavities · total length %3 mm",
                                     "几何：%1 个串联层 · 共 %2 个气腔 · 总长 %3 mm")
                                       .arg(layers.size())
                                       .arg(m_preview->cavities.size())
                                       .arg(total)
                                << t("Fixed base, freely moving tip", "固定底部，末端自由运动");
                    }
                    summary << t("Objective terms and their load cases", "目标项与各自工况");
                    QJsonArray goals;
                    for (int i = 0; i < m_goals->count(); ++i)
                    {
                        auto *item = m_goals->item(i);
                        auto goal = item->data(Qt::UserRole).toJsonObject();
                        auto kind = goal.value("kind").toString();
                        auto label = goalLabel(kind);
                        auto weight = goal.value("weight").toDouble(1.);
                        item->setText(label + t(" · Weight ", " · 权重 ") + QString::number(weight));
                        QString detail;
                        auto target = QString::number(goal.value("target").toDouble());
                        if (simp())
                        {
                            label = kind == "bend" ? t("Tip bending", "末端弯曲") : label;
                            detail = t("Tip load −Z %1 N%2", "末端 −Z 载荷 %1 N%2")
                                         .arg(goal.value("force_n").toDouble(1.))
                                         .arg(kind == "bend"
                                                  ? t(" · Target deflection %1 mm", " · 目标挠度 %1 mm").arg(target)
                                                  : QString{});
                        }
                        else if (kind.startsWith("workspace_"))
                        {
                            QStringList ids;
                            for (const auto channel : goal.value("workspace_channels").toArray())
                            {
                                ids << QString::number(channel.toInt());
                            }
                            detail = t("Boundary drives: channels %1; max pressure %2 kPa; %3 points per free axis; "
                                       "cases generated by integration",
                                       "边界积分驱动：通道 %1；最大压力 %2 kPa；每方向 %3 点")
                                         .arg(ids.join(", "))
                                         .arg(goal.value("workspace_pressure_kpa").toDouble())
                                         .arg(goal.value("gauss_order").toInt());
                        }
                        else
                        {
                            QStringList values;
                            QJsonObject pressures;
                            for (int channel : members.keys())
                            {
                                auto id = QString::number(channel);
                                auto pressure = goal.value("pressures_kpa")[id].toDouble();
                                pressures[id] = pressure;
                                values << id + ":" + QString::number(pressure);
                            }
                            goal["pressures_kpa"] = pressures;
                            detail = t("Pressure case (kPa): %1%2", "压力工况 (kPa)：%1%2")
                                         .arg(values.join(", "))
                                         .arg(t(" · Target ", " · 目标 ") + target);
                        }
                        goals.append(goal);
                        summary << t("%1. %2 · weight %3 · %4", "%1. %2 · 权重 %3 · %4")
                                       .arg(i)
                                       .arg(label)
                                       .arg(weight)
                                       .arg(detail);
                    }
                    options["objectives"] = goals;
                    summary << t("Preview, save or run the generated model, or expand its tree for further editing.",
                                 "生成后可直接预览、保存或进入优化器，也可展开模型继续细调。");
                    m_summary->setText(summary.join("<br><br>"));
                    task = definition::quickDocument(options, m_chinese);
                    m_create->setEnabled(!task.isEmpty());
                    m_error->clear();
                }
                catch (const std::exception &error)
                {
                    m_error->setText(QString::fromUtf8(error.what()));
                }
                m_busy = false;
            }
        };
    }

    QJsonObject quickStart(QWidget *parent, bool chinese, const QJsonObject &initial)
    {
        QuickstartDialog dialog(parent, chinese, initial);
        return dialog.exec() == QDialog::Accepted ? dialog.task : QJsonObject{};
    }
}
