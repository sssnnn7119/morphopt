#include "definition_editor.h"
#include "utils/json.h"
#include "application/definitions.h"
#include "visualization/viewport.h"
#include "visualization/scene.h"
#include "../model/definition.h"
#include "../model/initial_design.h"

#include <QApplication>
#include <limits>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include "widgets/file_dialogs.h"
#include <QSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QComboBox>
#include <QSettings>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace morphopt::gui
{
    using namespace definition;

    namespace
    {
        // A volume fraction is evaluated on the same samples as its SIMP material.
        QJsonObject bindVolumeBlocks(QJsonObject document)
        {
            const auto path = section(document, "updater") + "/params/materials";
            const auto updates = get(document, path).toArray();
            if (updates.isEmpty())
            {
                return document;
            }
            QHash<QString, QString> blocks;
            for (const QJsonValue item : get(document, section(document, "materials") + "/children").toArray())
            {
                blocks.insert(item["name"].toString(), item["params"]["elementname"].toString());
            }
            for (int i = 0; i < updates.size(); ++i)
            {
                const auto block = blocks.value(updates.at(i)["material_name"].toString());
                const auto terms = updates.at(i)["constraints"].toArray();
                for (int j = 0; j < terms.size(); ++j)
                {
                    if (terms.at(j)["type"] == "VolFrac" && terms.at(j)["params"]["elementname"] != block)
                    {
                        document =
                            put(document, path + QString("/%1/constraints/%2/params/elementname").arg(i).arg(j), block);
                    }
                }
            }
            return document;
        }

        class TreeDelegate final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
            {
                if (!index.data(Qt::UserRole + 2).toBool())
                {
                    QStyledItemDelegate::paint(painter, option, index);
                    return;
                }
                QStyleOptionViewItem view(option);
                initStyleOption(&view, index);
                const bool dark = view.palette.base().color().lightness() < 128;
                painter->save();
                painter->fillRect(view.rect, QColor(dark ? "#3b272c" : "#fbe6e8"));
                painter->setFont(view.font);
                painter->setPen(QColor(dark ? "#ffb4ba" : "#a52f38"));
                const auto bounds = view.widget->style()
                                        ->subElementRect(QStyle::SE_ItemViewItemText, &view, view.widget)
                                        .adjusted(3, 0, -3, 0);
                painter->drawText(bounds, Qt::AlignLeft | Qt::AlignVCenter,
                                  QFontMetrics(view.font).elidedText(view.text, Qt::ElideRight, bounds.width()));
                if (view.state & QStyle::State_Selected)
                {
                    painter->setPen(view.palette.highlight().color());
                    painter->drawRect(view.rect.adjusted(0, 0, -1, -1));
                }
                painter->restore();
            }
        };

        class HistoryDelegate final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            struct Edge
            {
                int first, last, from, to;
            };
            QList<Edge> edges;
            int maxLane = 0;

            QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
            {
                auto size = QStyledItemDelegate::sizeHint(option, index);
                size.setHeight(28);
                return size;
            }

            void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
            {
                QStyleOptionViewItem view(option);
                initStyleOption(&view, index);
                const auto text = view.text;
                view.text.clear();
                painter->save();
                view.widget->style()->drawControl(QStyle::CE_ItemViewItem, &view, painter, view.widget);
                painter->setRenderHint(QPainter::Antialiasing);
                const auto rect = option.rect;
                const auto middle = rect.center().y();
                const auto x = [&](int lane) { return rect.left() + 12 + 18 * lane; };
                const auto color = [&](int lane)
                {
                    constexpr QRgb dark[] = {0x48a9e8, 0xd08bda, 0xe3a44b, 0x63bd91, 0xdd7373, 0x8e9ee8};
                    constexpr QRgb light[] = {0x2175ad, 0x9565a8, 0xa07829, 0x358566, 0xb9535a, 0x6e74b2};
                    return QColor::fromRgb(view.palette.base().color().lightness() < 128 ? dark[lane % 6]
                                                                                         : light[lane % 6]);
                };
                for (const auto &edge : edges)
                {
                    if (index.row() < edge.first || index.row() > edge.last)
                    {
                        continue;
                    }
                    painter->setPen(QPen(color(edge.to), 2, Qt::SolidLine, Qt::RoundCap));
                    if (index.row() == edge.first)
                    {
                        painter->drawLine(x(edge.from), middle, x(edge.to), middle);
                    }
                    painter->drawLine(x(edge.to), index.row() == edge.first ? middle : rect.top(), x(edge.to),
                                      index.row() == edge.last ? middle : rect.bottom());
                }
                const int lane = index.data(Qt::UserRole + 1).toInt();
                const bool current = index.data(Qt::UserRole + 2).toBool();
                const int radius = current ? 5 : 4;
                painter->setPen(QPen(color(lane), 2));
                painter->setBrush(color(lane));
                painter->drawEllipse(QPoint(x(lane), middle), radius, radius);
                view.font.setBold(current);
                painter->setFont(view.font);
                const auto selected = view.palette.base().color().lightness() < 128 ? Qt::white : Qt::black;
                painter->setPen((view.state & QStyle::State_Selected) ? QColor(selected) : view.palette.text().color());
                const auto bounds = rect.adjusted(50 + maxLane * 18, 0, -6, 0);
                painter->drawText(bounds, Qt::AlignLeft | Qt::AlignVCenter,
                                  QFontMetrics(view.font).elidedText(text, Qt::ElideRight, bounds.width()));
                painter->restore();
            }
        };
    }

    QToolButton *DefinitionEditor::action(const QString &caption, const std::function<void()> &slot, bool danger)
    {
        auto *control = new QToolButton;
        control->setText(caption);
        control->setProperty("actionRole", danger ? "danger" : "secondary");
        control->setFixedHeight(30);
        if (slot)
        {
            connect(control, &QToolButton::clicked, this, slot);
        }
        return control;
    }

    QMenu *DefinitionEditor::collection(const QString &caption, QVBoxLayout *layout)
    {
        auto *header = new QHBoxLayout;
        auto *title = new QLabel(caption);
        title->setProperty("textRole", "sectionHeading");
        header->addWidget(title);
        header->addStretch();
        auto *add = action(t("Add", "添加"));
        auto *menu = new QMenu(add);
        add->setMenu(menu);
        add->setProperty("menuButton", true);
        add->setPopupMode(QToolButton::InstantPopup);
        header->addWidget(add);
        (layout ? layout : m_form)->addLayout(header);
        return menu;
    }

    QJsonObject DefinitionEditor::blankDocument(const QString &label)
    {
        auto root = node("problem", label);
        auto cases = node("steps", "Load steps");
        cases["params"] = QJsonObject{{"step_values", QJsonObject{{"load_case_1", QJsonObject{}}}}};
        root["children"] = QJsonArray{node("geometry", "Geometry"),
                                      node("loads", "Loads"),
                                      cases,
                                      node("materials", "Materials"),
                                      node("objective", "Objective Function"),
                                      node("solver", "Solver"),
                                      node("updater", "Updater")};
        return {{"root", root}, {"label", label}, {"result_folder", "outputs/" + label}};
    }

    QPushButton *DefinitionEditor::button(const QString &title, std::function<void()> action)
    {
        auto *b = new QPushButton(title);
        connect(b, &QPushButton::clicked, this, std::move(action));
        return b;
    }

    DefinitionEditor::DefinitionEditor(QWidget *parent) : QWidget(parent)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        const QSettings settings;
        m_device = settings.value("run/device", "cpu").toString();
        m_workers = settings.value("run/workers", "").toString();
        m_iterations = settings.value("run/iterations", 0).toInt();
        m_split = new QSplitter;
        auto *split = m_split;
        split->setChildrenCollapsible(false);
        layout->addWidget(split);
        auto *left = new QSplitter(Qt::Vertical);
        left->setChildrenCollapsible(false);
        m_tree = new QTreeWidget;
        m_tree->setObjectName("modelTree");
        m_tree->setHeaderHidden(true);
        m_tree->setItemDelegate(new TreeDelegate(m_tree));
        m_tree->setIndentation(20);
        m_tree->setUniformRowHeights(true);
        m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_tree, &QTreeWidget::currentItemChanged, this,
                [this](QTreeWidgetItem *item)
                {
                    if (!item || m_rendering)
                    {
                        return;
                    }
                    m_path = item->data(0, Qt::UserRole).toString();
                    m_coalescing.clear();
                    editPage();
                    m_scroll->verticalScrollBar()->setValue(0);
                    emit selectionChanged(item->data(0, Qt::UserRole + 1).toString());
                });
        connect(m_tree, &QTreeWidget::customContextMenuRequested, this,
                [this](QPoint p)
                {
                    auto *item = m_tree->itemAt(p);
                    if (!item)
                    {
                        return;
                    }
                    m_tree->setCurrentItem(item);
                    QMenu actions(this);
                    menu(actions);
                    if (!actions.isEmpty())
                    {
                        actions.exec(m_tree->viewport()->mapToGlobal(p));
                    }
                });
        left->addWidget(m_tree);
        auto *history = new QWidget;
        auto *historyLayout = new QVBoxLayout(history);
        historyLayout->setContentsMargins(0, 0, 0, 0);
        auto *bar = new QHBoxLayout;
        m_historyTitle = new QLabel;
        m_historyTitle->setProperty("textRole", "sectionHeading");
        bar->addWidget(m_historyTitle);
        bar->addStretch();
        m_undo = action({}, [this] { undo(); });
        m_redo = action({}, [this] { redo(); });
        m_undo->setObjectName("undoEdit");
        m_redo->setObjectName("redoEdit");
        m_undo->setFocusPolicy(Qt::NoFocus);
        m_redo->setFocusPolicy(Qt::NoFocus);
        bar->addWidget(m_undo);
        bar->addWidget(m_redo);
        historyLayout->addLayout(bar);
        m_timeline = new QListWidget;
        m_timeline->setObjectName("editHistory");
        m_timeline->setItemDelegate(new HistoryDelegate(m_timeline));
        m_timeline->setUniformItemSizes(true);
        m_timeline->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        connect(m_timeline, &QListWidget::itemActivated, this,
                [this](QListWidgetItem *item) { restore(item->data(Qt::UserRole).toInt()); });
        historyLayout->addWidget(m_timeline);
        left->addWidget(history);
        left->setSizes({500, 260});
        split->addWidget(left);
        m_tabs = new QTabWidget;
        m_scroll = new QScrollArea;
        m_scroll->setWidgetResizable(true);
        m_scroll->setFrameShape(QFrame::NoFrame);
        m_tabs->addTab(m_scroll, QString());
        m_tabs->addTab(createSource(), QString());
        m_tabs->addTab(createAssets(), QString());
        connect(m_tabs, &QTabWidget::currentChanged, this, &DefinitionEditor::refreshTab);
        split->addWidget(m_tabs);
        m_tabs->setMinimumWidth(440);
        split->setStretchFactor(0, 0);
        split->setStretchFactor(1, 1);
        split->setSizes({230, 560});
        setDocument(blankDocument(), QDir::currentPath());
        setLanguage(true);
        qApp->installEventFilter(this);
    }

    void DefinitionEditor::setDocument(const QJsonObject &document, const QString &baseDirectory)
    {
        m_document = m_saved = bindVolumeBlocks(document);
        m_base = baseDirectory;
        m_path.clear();
        m_tree->clear();
        m_cursor = 0;
        m_history = {{m_document, m_path, {}}};
        m_faceCounts.clear();
        m_pendingBounds.clear();
        m_order.clear();
        if (!m_sourceOrder.isEmpty())
        {
            const auto original = Json::parse(m_sourceOrder.constData(), nullptr, false);
            if (original.contains("root") && original["root"].contains("children"))
            {
                for (const auto &section : original["root"]["children"])
                {
                    if (section.contains("kind") && section["kind"] == "steps" && section.contains("params") &&
                        section["params"].contains("step_values"))
                    {
                        for (const auto &step : section["params"]["step_values"].items())
                        {
                            m_order.append(QString::fromStdString(step.key()));
                        }
                    }
                }
            }
        }
        const auto namesList = names(m_document, "case");
        m_order.removeIf([&](const auto &id) { return !namesList.contains(id); });
        for (const auto &id : namesList)
        {
            if (!m_order.contains(id))
            {
                m_order << id;
            }
        }
        m_savedOrder = m_history[m_cursor].order = m_order;
        m_coalescing.clear();
        m_tabs->setCurrentIndex(0);
        refresh();
        emit issuesChanged();
        emit historyChanged();
    }

    void DefinitionEditor::replacePart(int index, const QJsonObject &part)
    {
        const auto path = section(m_document, "geometry") + "/children/" + QString::number(index);
        if (get(m_document, path)["kind"] != "part" || part["kind"] != "part")
        {
            return;
        }
        auto document = put(m_document, path, part);
        if (typeName(part).endsWith("BoundaryPart"))
        {
            document = syncBoundarySets(document, path, {}, m_base);
        }
        commit(document, t("Convert CAD part", "转换 CAD 部件"), path);
    }

    void DefinitionEditor::setBaseDirectory(const QString &directory, const QJsonObject &savedDocument)
    {
        if (m_base != directory)
        {
            for (auto &revision : m_history)
            {
                revision.document = relocate(revision.document, m_base, directory);
            }
            m_saved = relocate(m_saved, m_base, directory);
            m_base = directory;
        }
        else if (savedDocument.isEmpty() || savedDocument == m_document)
        {
            return;
        }
        if (!savedDocument.isEmpty())
        {
            m_history[m_cursor].document = savedDocument;
        }
        m_document = m_history.at(m_cursor).document;
        refresh();
        emit issuesChanged();
    }

    void DefinitionEditor::attachPreview(Viewport *view)
    {
        m_preview = view;
        connect(view, &Viewport::partPreviewReady, this, &DefinitionEditor::partPreviewReady);
        m_split->addWidget(view);
        m_split->setStretchFactor(2, 1);
        m_split->setSizes({230, 560, 460});
    }

    void DefinitionEditor::setDevice(const QString &device)
    {
        if (device == m_device || device.trimmed().isEmpty())
        {
            return;
        }
        m_device = device;
        QSettings().setValue("run/device", device);
        if (auto *combo = m_scroll->widget()->findChild<QComboBox *>("device"))
        {
            const QSignalBlocker block(combo);
            combo->setCurrentText(device);
        }
        emit deviceChanged(m_device);
    }

    void DefinitionEditor::setLanguage(bool chinese)
    {
        m_chinese = chinese;
        m_historyTitle->setText(t("Edit history", "操作历史"));
        m_timeline->setToolTip(
            t("Double-click a history node or press Enter to restore it. Editing an earlier state creates a branch and keeps existing "
              "branches.",
              "双击历史节点或按回车键恢复状态。回退后编辑会创建新分支，原分支保留；重做沿最近访问的分支前进。"));
        m_undo->setText(t("Undo", "撤销"));
        m_redo->setText(t("Redo", "重做"));
        m_tabs->setTabText(0, t("Edit", "编辑"));
        m_tabs->setTabText(1, t("Task (.morph, read-only)", "任务文件（.morph，只读）"));
        m_tabs->setTabText(2, t("Assets", "资产"));
        refresh();
    }

    void DefinitionEditor::markSaved()
    {
        m_saved = m_document;
        m_savedOrder = m_order;
        m_coalescing.clear();
        refreshHistory();
        emit historyChanged();
    }

    bool DefinitionEditor::historyCapacity(int limit)
    {
        const int count = historySize();
        if (count < limit)
        {
            return true;
        }
        QDialog dialog(this);
        dialog.setWindowTitle(t("Operation history has reached its limit", "操作历史已达到上限"));
        auto *layout = new QVBoxLayout(&dialog);
        auto *hint = new QLabel(
            t("The history contains %1 nodes. The limit is %2.\nClearing history keeps the current model and removes "
              "all other entries.\nTo retain the entire history, enter a limit above the current number of nodes.",
              "当前保留 %1 个历史节点，上限为 "
              "%2。\n清理将删除除当前状态以外的全部操作历史，模型内容保持不变。\n如需保留全部历史，请输入大于当前节点总"
              "数的新上限。")
                .arg(count)
                .arg(limit));
        hint->setWordWrap(true);
        layout->addWidget(hint);
        auto *form = new QFormLayout;
        auto *newLimit = new QSpinBox;
        newLimit->setRange(count + 1, std::numeric_limits<int>::max());
        newLimit->setValue(limit <= std::numeric_limits<int>::max() / 2 ? qMax(count + 1, limit * 2)
                                                                        : std::numeric_limits<int>::max());
        newLimit->setKeyboardTracking(false);
        form->addRow(t("New node limit", "新的节点上限"), newLimit);
        layout->addLayout(form);
        auto *buttons = new QHBoxLayout;
        buttons->addStretch();
        auto *clear = new QPushButton(t("Clear history", "清理历史"));
        auto *expand = new QPushButton(t("Increase limit", "扩大上限"));
        auto *cancel = new QPushButton(t("Cancel", "取消"));
        expand->setDefault(true);
        buttons->addWidget(clear);
        buttons->addWidget(expand);
        buttons->addWidget(cancel);
        layout->addLayout(buttons);
        connect(clear, &QPushButton::clicked, &dialog, &QDialog::accept);
        connect(expand, &QPushButton::clicked, &dialog,
                [&]
                {
                    if (!newLimit->hasAcceptableInput())
                    {
                        newLimit->setFocus();
                        newLimit->selectAll();
                        return;
                    }
                    newLimit->interpretText();
                    dialog.done(2);
                });
        connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
        const auto result = dialog.exec();
        if (result == 0)
        {
            return false;
        }
        if (result == 2)
        {
            limit = newLimit->value();
        }
        else
        {
            m_history = {{m_document, m_path, {}}};
            m_history[0].order = m_order;
            m_cursor = 0;
            m_coalescing.clear();
        }
        QSettings().setValue("history/max_nodes", limit);
        return true;
    }

    void DefinitionEditor::setHistoryLimit(int limit)
    {
        if (limit < 1)
        {
            return;
        }
        if (limit >= historySize())
        {
            QSettings().setValue("history/max_nodes", limit);
        }
        else if (!historyCapacity(limit))
        {
            return;
        }
        refreshHistory();
        emit historyChanged();
    }

    void DefinitionEditor::undo()
    {
        restore(m_history.at(m_cursor).parent);
    }
    void DefinitionEditor::redo()
    {
        restore(m_history.at(m_cursor).preferred);
    }

    void DefinitionEditor::restore(int row)
    {
        if (row < 0 || row >= m_history.size() || row == m_cursor)
        {
            return;
        }
        m_cursor = row;
        m_pendingBounds.clear();
        for (int child = row; child > 0; child = m_history.at(child).parent)
        {
            m_history[m_history.at(child).parent].preferred = child;
        }
        m_document = m_history.at(row).document;
        m_order = m_history.at(row).order;
        m_path = m_history.at(row).selection;
        refresh();
        emit documentChanged();
        emit issuesChanged();
        emit historyChanged();
    }

    void DefinitionEditor::partPreviewReady(const QString &name, int count)
    {
        if (m_pendingBounds.values().contains(name))
        {
            const auto path = section(m_document, "materials") + "/children";
            auto materials = get(m_document, path).toArray();
            const auto emptyBox = defaults("material", "SIMP_BSPFieldMaterials").value("bounding_box");
            for (int i = 0; i < materials.size(); ++i)
            {
                auto material = materials.at(i).toObject();
                const auto id = material["name"].toString();
                if (m_pendingBounds.value(id) != name)
                {
                    continue;
                }
                m_pendingBounds.remove(id);
                const auto params = material["params"].toObject();
                // Respect edits made while the preview worker was running.
                if (params["part_name"] == name && params["bounding_box"] == emptyBox)
                {
                    material["params"] = assignSimpPart(params, name, id);
                    materials.replace(i, material);
                }
            }
            change(path, materials, true);
        }
        if (!count || m_faceCounts.value(name, -1) == count)
        {
            return;
        }
        m_faceCounts.insert(name, count);
        updateIssues();
        emit issuesChanged();
        const auto kind = get(m_document, m_path.section('/', 0, 3))["kind"];
        if (kind == "geometry" || kind == "loads" || m_path == "@fea")
        {
            editPage();
        }
    }

    void DefinitionEditor::commit(const QJsonObject &source, const QString &title, const QString &select, bool redraw,
                                  QStringList order)
    {
        if (order.isEmpty())
        {
            order = m_order;
        }
        const auto document = bindVolumeBlocks(source);
        const auto cases = names(document, "case");
        order.removeIf([&](const QString &id) { return !cases.contains(id); });
        for (const auto &id : cases)
        {
            if (!order.contains(id))
            {
                order.append(id);
            }
        }
        if (m_rendering || (m_document == document && order == m_order))
        {
            return;
        }
        const bool merge = !redraw && m_cursor > 0 && !m_coalescing.isEmpty() && m_coalescing == title;
        if (!merge)
        {
            if (!historyCapacity(QSettings().value("history/max_nodes", 100).toInt()))
            {
                refresh();
                return;
            }
            const auto next = static_cast<int>(m_history.size());
            m_history[m_cursor].selection = m_path;
            m_history[m_cursor].preferred = next;
            m_history[m_cursor].children.append(next);
            m_history.append(Revision{document, select, title, m_cursor});
            m_cursor = next;
        }
        else
        {
            m_history[m_cursor].document = document;
        }
        m_document = document;
        m_order = m_history[m_cursor].order = order;
        m_path = select;
        m_coalescing = title;
        if (redraw)
        {
            refresh();
        }
        else
        {
            refreshHistory();
            updateIssues();
        }
        emit documentChanged();
        emit issuesChanged();
        emit historyChanged();
    }

    void DefinitionEditor::change(const QString &path, const QJsonValue &value, bool redraw)
    {
        auto document = m_document;
        if (path.contains("/step_values/"))
        {
            // Sparse cases can omit a load. Preserve existing components and use
            // the same defaults shown in the form for the remaining entries.
            const auto parent = path.section('/', 0, -2);
            const auto values = get(document, parent).toArray();
            if (path.section('/', -1).toInt() >= values.size())
            {
                for (const QJsonValue load : get(document, section(document, "loads") + "/children").toArray())
                {
                    if (child(parent.section('/', 0, -2), load["name"].toString()) == parent)
                    {
                        document = put(document, parent, loadDefaults(typeName(load.toObject()), values));
                        break;
                    }
                }
            }
        }
        document = put(document, path, value);
        // Keep existing references while the replacement file is missing or invalid.
        const auto params = path.endsWith("/params/file") ? get(document, path.section('/', 0, -2)).toObject()
                                                           : QJsonObject{};
        if (path.endsWith("/params/fix_end_caps") ||
            (params["type"] == "cpgeo_file" && initialDesign(params, m_base).error.isEmpty()))
        {
            document = syncBoundarySets(document, path.section('/', 0, -5), {}, m_base);
        }
        commit(document, path, m_path, redraw);
    }

    void DefinitionEditor::refreshHistory()
    {
        const QSignalBlocker blocked(m_timeline);
        m_timeline->clear();
        auto *graph = static_cast<HistoryDelegate *>(m_timeline->itemDelegate());
        graph->edges.clear();
        graph->maxLane = 0;
        QHash<int, int> active;
        for (int id = m_cursor; id > 0; id = m_history.at(id).parent)
        {
            active.insert(m_history.at(id).parent, id);
        }
        struct Step
        {
            int id, lane, parentRow, parentLane;
            bool main;
        };
        QString undoTitle, redoTitle;
        QList<Step> pending{{0, 0, -1, 0, true}};
        while (!pending.isEmpty())
        {
            const auto step = pending.takeLast();
            const auto &rev = m_history.at(step.id);
            const auto row = m_timeline->count();
            graph->maxLane = qMax(graph->maxLane, step.lane);
            if (step.parentRow >= 0)
            {
                graph->edges.append({step.parentRow, row, step.parentLane, step.lane});
            }
            QString entry = step.id == 0 ? t("Initial state", "初始状态") : rev.label;
            if (entry.startsWith('/'))
            {
                const auto path = rev.selection;
                const auto data = get(rev.document, path);
                auto target = data["name"].toString();
                if (target.isEmpty())
                {
                    target = entry.section('/', -1);
                }
                entry = t("Modified ", "修改 ") + target;
            }
            QStringList status;
            if (step.id == m_cursor)
            {
                status << t("Current", "当前");
                undoTitle = entry;
            }
            if (step.id == m_history.at(m_cursor).preferred)
            {
                redoTitle = entry;
            }
            if (rev.document == m_saved && rev.order == m_savedOrder)
            {
                status << t("Saved", "已保存");
            }
            QString text = QString::number(step.id) + " · " + entry;
            if (!status.isEmpty())
            {
                text += " [" + status.join(" / ") + "]";
            }
            auto *item = new QListWidgetItem(text, m_timeline);
            item->setToolTip(text);
            item->setData(Qt::UserRole, step.id);
            item->setData(Qt::UserRole + 1, step.lane);
            item->setData(Qt::UserRole + 2, step.id == m_cursor);
            if (step.id == m_cursor)
            {
                m_timeline->setCurrentItem(item);
            }
            int primary = step.main ? active.value(step.id, -1) : rev.preferred;
            if (primary >= 0)
            {
                pending.append({primary, step.lane, row, step.lane, step.main});
            }
            int lane = step.lane + rev.children.size() - (primary >= 0 ? 1 : 0);
            for (auto it = rev.children.crbegin(); it != rev.children.crend(); ++it)
            {
                if (*it != primary)
                {
                    pending.append({*it, lane--, row, step.lane, false});
                }
            }
        }
        m_undo->setEnabled(canUndo());
        m_redo->setEnabled(canRedo());
        const auto shortcut = [](QKeySequence::StandardKey key) { return QKeySequence(key).toString(QKeySequence::NativeText); };
        m_undo->setToolTip(canUndo() ? t("Undo %1 (%2)", "撤销%1（%2）").arg(undoTitle, shortcut(QKeySequence::Undo))
                                    : t("Nothing to undo", "没有可撤销的操作"));
        m_redo->setToolTip(canRedo() ? t("Redo %1 (%2)", "重做%1（%2）").arg(redoTitle, shortcut(QKeySequence::Redo))
                                    : t("Nothing to redo", "没有可重做的操作"));
    }

    void DefinitionEditor::selectName(const QString &name, const QString &part)
    {
        if (name.isEmpty())
        {
            return;
        }
        const auto face = name.section('.', -1);
        const auto target = face.startsWith("surface_") ? face.section('_', 0, 1) : face;
        QTreeWidgetItem *owner = nullptr;
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        {
            const auto id = (*it)->data(0, Qt::UserRole + 1).toString();
            if (!part.isEmpty() && id == part && get(m_document, (*it)->data(0, Qt::UserRole).toString())["kind"] == "part")
            {
                owner = *it;
            }
            if (id == target && (part.isEmpty() || (owner && (*it)->parent() == owner)))
            {
                owner = *it;
                break;
            }
        }
        if (owner)
        {
            m_tree->setCurrentItem(owner);
            m_tree->scrollToItem(owner);
            m_tabs->setCurrentIndex(0);
        }
    }

    void DefinitionEditor::refresh()
    {
        m_rendering = true;
        m_coalescing.clear();
        const QSignalBlocker blocked(m_tree);
        QSet<QString> collapsed;
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        {
            if ((*it)->childCount() && !(*it)->isExpanded())
            {
                collapsed.insert((*it)->data(0, Qt::UserRole).toString());
            }
        }
        m_tree->clear();
        QTreeWidgetItem *chosen = nullptr;
        auto item = [&](QTreeWidgetItem *parent, const QString &path, const QString &title, const QString &id)
        {
            auto *entry = new QTreeWidgetItem(parent, {title});
            entry->setData(0, Qt::UserRole, path);
            entry->setData(0, Qt::UserRole + 1, id);
            entry->setExpanded(!collapsed.contains(path));
            if (path == m_path)
            {
                chosen = entry;
            }
            return entry;
        };
        const auto visit = [&](const auto &self, QTreeWidgetItem *parent, const QJsonValue &data, const QString &path,
                               int surface) -> void
        {
            const auto kind = data["kind"].toString();
            const auto type = typeName(data.toObject());
            const auto meta = spec(kind, type);
            auto id = data["name"].toString();
            if (kind == "surface")
            {
                id = "surface_" + QString::number(surface);
            }
            if (kind == "cad_operation")
            {
                id = data["params"]["operation_id"].toString(id);
            }
            const bool section = path == "/root" || path.count('/') == 3;
            QString title = section ? label(meta["label"]) : id;
            if (title.isEmpty())
            {
                title = type;
            }
            const auto cls = meta["class"].toString(section              ? QString()
                                                    : kind == "instance" ? QString("Instance")
                                                                         : type);
            if (!cls.isEmpty())
            {
                title += " [" + cls + "]";
            }
            if (type.endsWith("BoundaryPart") || type == "SIMP_BSPFieldMaterials")
            {
                title += t(" · Updatable", " · 可更新");
            }
            auto *entry = item(parent, path, title, id);
            if (section)
            {
                auto font = entry->font(0);
                font.setBold(true);
                entry->setFont(0, font);
            }
            if (kind == "problem")
            {
                auto branch = [&](QTreeWidgetItem *owner, const QString &key, const QString &name)
                {
                    auto *row = item(owner, key, name, key);
                    auto font = row->font(0);
                    font.setBold(true);
                    row->setFont(0, font);
                    return row;
                };
                auto add = [&](QTreeWidgetItem *owner, const QString &kind)
                {
                    const auto key = definition::section(m_document, kind);
                    if (!key.isEmpty())
                    {
                        self(self, owner, get(m_document, key), key, -1);
                    }
                };
                auto *params = branch(entry, "@params", t("Model parameters [Params]", "模型参数 [Params]"));
                add(params, "geometry");
                auto *loads = branch(params, "@fea",
                                     t("Loads and boundary conditions [FEAParams]", "载荷与边界条件 [FEAParams]"));
                add(loads, "loads");
                add(loads, "steps");
                add(params, "materials");
                add(entry, "solver");
                add(entry, "updater");
                if (definition::section(m_document, "updater").isEmpty())
                {
                    add(entry, "objective");
                }
                return;
            }
            const auto children = data["children"].toArray();
            int surfaceId = 0;
            for (int pass = 0; pass < (kind == "part" ? 2 : 1); ++pass)
            {
                for (int i = 0; i < children.size(); ++i)
                {
                    const auto node = children.at(i);
                    if (kind == "part" && (node["kind"] == "instance") != (pass == 0))
                    {
                        continue;
                    }
                    self(self, entry, node, path + "/children/" + QString::number(i),
                         node["kind"] == "surface" ? surfaceId++ : -1);
                }
            }
            if (kind == "objective")
            {
                for (bool metric : {false, true})
                {
                    if (metric)
                    {
                        const auto variables = path + "/params/objective_function/variables";
                        const auto entries = get(m_document, variables).toObject();
                        for (const auto &name : entries.keys())
                        {
                            const auto caption =
                                name + " · " +
                                (entries.value(name)["type"] == "python" ? t("Python script", "Python 脚本")
                                                                         : t("Displacement/rotation", "位移/转角"));
                            item(entry, child(variables, name), caption, name);
                        }
                    }
                    const auto target = path + (metric ? "/params/metrics_terms" : "/params/objective_terms");
                    int index = 0;
                    for (const QJsonValue term : get(m_document, target).toArray())
                    {
                        const auto key = QString::number(index++);
                        auto caption = metric ? t("Metric ", "指标 ") +
                                                    (term["name"].toString().isEmpty() ? key : term["name"].toString())
                                              : t("Objective ", "目标 ") + "term_" + key;
                        caption += " · ";
                        caption += termTitle(term["type"].toString(), metric);
                        item(entry, target + "/" + key, caption, caption);
                    }
                }
            }
            if (kind == "steps")
            {
                for (const auto &name : m_order)
                {
                    item(entry, child(path + "/params/step_values", name), name + " [LoadCase]", name);
                }
            }
            if (kind != "updater")
            {
                return;
            }
            auto objective = definition::section(m_document, "objective");
            if (!objective.isEmpty())
            {
                self(self, entry, get(m_document, objective), objective, -1);
            }
            for (bool material : {false, true})
            {
                const QString category = material ? "materials" : "geometry";
                int index = 0;
                for (const QJsonValue config : data["params"][category].toArray())
                {
                    const auto owner = path + "/params/" + category + "/" + QString::number(index++);
                    const auto name = config[material ? "material_name" : "part_name"].toString();
                    const auto cls = material ? "UpdaterSIMPMaterial"
                                     : names(m_document, "OffsetBoundaryPart").contains(name)
                                         ? "UpdaterOffsetBoundaryPart"
                                         : "UpdaterBoundaryPart";
                    const auto title = (m_chinese ? name + " 的优化器" : "Updater for " + name) + " [" + cls + "]";
                    auto *updater = item(entry, owner, title, name);
                    auto font = updater->font(0);
                    font.setBold(true);
                    updater->setFont(0, font);
                    for (const QString &key : {"objective_functions", "symmetry_constraints", "constraints"})
                    {
                        const bool symmetry = key == "symmetry_constraints", penalty = key == "constraints";
                        if (material && symmetry)
                        {
                            continue;
                        }
                        const auto caption = symmetry ? t("Geometry symmetry constraints", "几何对称约束")
                                             : penalty
                                                 ? (material ? t("Material penalty constraints", "材料罚函数约束")
                                                             : t("Geometry penalty constraints", "几何罚函数约束"))
                                                 : t("Sub-optimization objectives", "子优化目标函数");
                        const auto groupPath = owner + "/" + key;
                        auto *group = item(updater, groupPath, caption, key);
                        const auto family = symmetry  ? "surface_constraint"
                                            : penalty ? "penalty_term"
                                                      : "objective_term";
                        int i = 0;
                        for (const QJsonValue rule : config[key].toArray())
                        {
                            const auto type = rule["type"].toString();
                            const auto meta = spec(family, type);
                            auto labelText = label(meta["label"]);
                            if (labelText.isEmpty())
                            {
                                labelText = type;
                            }
                            const auto backend = meta["class"].toString();
                            if (!backend.isEmpty())
                            {
                                labelText += " [" + backend + "]";
                            }
                            item(group, groupPath + "/" + QString::number(i++), labelText, type);
                        }
                    }
                }
            }
        };
        visit(visit, m_tree->invisibleRootItem(), m_document["root"], "/root", 0);
        updateIssues();
        if (!chosen)
        {
            m_path.clear();
        }
        m_tree->setCurrentItem(chosen);
        refreshHistory();
        editPage();
        refreshTab();
        m_rendering = false;
    }

    void DefinitionEditor::menu(QMenu &menu)
    {
        const auto data = get(m_document, m_path);
        const auto kind = data["kind"].toString(), type = typeName(data.toObject()), name = data["name"].toString();
        if (kind == "geometry")
        {
            addOptions(menu.addMenu(t("Add part", "添加部件")), m_path, "part");
        }
        if (kind == "loads")
        {
            addOptions(menu.addMenu(t("Add load or constraint", "添加载荷或约束")), m_path, "fea_component");
        }
        if (kind == "materials")
        {
            addOptions(menu.addMenu(t("Add material", "添加材料")), m_path, "material");
        }
        if (kind == "steps")
        {
            menu.addAction(t("Load case [LoadCase]", "载荷工况 [LoadCase]"), this, &DefinitionEditor::addCase);
        }
        if (kind == "updater")
        {
            updaterTargets(menu.addMenu(t("Add updater", "添加优化器")));
        }
        if (kind == "part")
        {
            menu.addAction(t("Add instance", "添加实例"), this, [this] { addNode("instance", {}); });
            menu.addSeparator();
            if (type.endsWith("BoundaryPart"))
            {
                addOptions(menu.addMenu(t("Add surface", "添加曲面")), m_path, "surface");
                menu.addSeparator();
            }
            if (type == "CADPart")
            {
                addOptions(&menu, m_path, "cad_operation", true);
                menu.addAction(t("Convert to BoundaryPart", "转换为 BoundaryPart"), this,
                               [this, name] { emit convertCadRequested(name); });
                menu.addSeparator();
            }
        }
        const bool updater = m_path.contains("/params/geometry/") || m_path.contains("/params/materials/");
        const bool material = m_path.contains("/params/materials/");
        if (updater && m_path.count('/') == 6)
        {
            menu.addAction(material ? t("Delete this material updater", "删除该材料优化器")
                                    : t("Delete this geometry updater", "删除该几何优化器"),
                           this, &DefinitionEditor::removeItem);
            return;
        }
        if (updater && m_path.count('/') == 7)
        {
            const auto key = m_path.section('/', -1);
            const auto caption = key == "constraints"           ? t("Add penalty constraint", "添加罚函数约束")
                                 : key == "objective_functions" ? t("Add objective", "添加目标项")
                                                                : t("Add symmetry constraint", "添加对称约束");
            updaterOptions(menu.addMenu(caption), m_path, material);
            return;
        }
        const bool component = kind == "part" || kind == "surface" || kind == "material" || kind == "fea_component";
        const bool step = m_path.contains("/step_values/");
        if (component || kind == "instance" || kind == "cad_operation" || step || updater)
        {
            if (component)
            {
                menu.addAction(t("Copy", "复制"), this, &DefinitionEditor::duplicateItem);
            }
            menu.addAction(t("Move up", "上移"), this, [this] { moveItem(-1); });
            menu.addAction(t("Move down", "下移"), this, [this] { moveItem(1); });
            if (!updater && !step)
            {
                menu.addSeparator();
            }
            const auto caption = kind == "part"            ? t("Delete part", "删除部件")
                                 : kind == "instance"      ? t("Delete instance", "删除实例")
                                 : kind == "cad_operation" ? t("Delete CAD operation", "删除 CAD 操作")
                                 : kind == "surface"       ? t("Delete surface", "删除曲面")
                                                           : t("Delete", "删除");
            menu.addAction(caption, this, &DefinitionEditor::removeItem);
        }
        if (type.endsWith("BoundaryPart") || type == "SIMP_BSPFieldMaterials")
        {
            const bool material = kind == "material";
            auto *create = menu.addAction(t("Create updater for this component", "为此组件创建优化器"), this,
                                          [=, this] { addUpdater(name, material); });
            for (const QJsonValue config :
                 get(m_document, section(m_document, "updater") + (material ? "/params/materials" : "/params/geometry"))
                     .toArray())
            {
                if (config[material ? "material_name" : "part_name"] == name)
                {
                    create->setEnabled(false);
                }
            }
        }
    }

    static QString uniqueName(const QStringList &used, const QString &prefix)
    {
        int i = 1;
        while (used.contains(prefix + QString::number(i)))
        {
            ++i;
        }
        return prefix + QString::number(i);
    }

    QJsonObject DefinitionEditor::assignSimpPart(QJsonObject params, const QString &name, const QString &material)
    {
        m_pendingBounds.remove(material);
        const bool changed = params.value("part_name") != name;
        params["part_name"] = name;
        if (changed)
        {
            params["elementname"] = "";
            if (!params.contains("file"))
            {
                params["bounding_box"] = defaults("material", "SIMP_BSPFieldMaterials").value("bounding_box");
            }
        }
        for (const QJsonValue item : get(m_document, section(m_document, "geometry") + "/children").toArray())
        {
            if (item["name"] != name)
            {
                continue;
            }
            const auto part = item.toObject();
            const auto elements = partSets(part, m_base).elements;
            if (elements.size() == 1)
            {
                params["elementname"] = elements.first();
            }
            if (params.contains("file"))
            {
                break;
            }
            const auto bounds = m_preview ? m_preview->designBounds(part, m_base) : partBounds(part, m_base);
            if (!bounds.isEmpty())
            {
                params["bounding_box"] = bounds;
            }
            else if (m_preview && (part["params"]["type"] == "CADPart" || part["params"]["type"] == "INPPart"))
            {
                m_pendingBounds.insert(material, name);
            }
            break;
        }
        return params;
    }

    void DefinitionEditor::addNode(const QString &kind, const QString &type)
    {
        const auto target = m_path + "/children";
        auto items = get(m_document, target).toArray();
        QString prefix = spec(kind, type)["prefix"].toString(kind == "part" ? "part" : kind + "_");
        if (kind == "instance")
        {
            prefix = get(m_document, m_path + "/name").toString() + "-";
        }
        if (kind == "cad_operation")
        {
            prefix = type + "-";
        }
        const QString name = kind == "surface" ? QString() : uniqueName(names(m_document, kind), prefix);
        auto next = node(kind, name, type);
        auto params = next.value("params").toObject();
        if (type == "cpgeo_cylinder")
        {
            params["fix_end_caps"] = surfaceTypes(get(m_document, m_path).toObject()).isEmpty();
        }
        if (kind == "material")
        {
            const auto parts = names(m_document, "part");
            if (parts.size() == 1)
            {
                if (type == "SIMP_BSPFieldMaterials")
                {
                    params = assignSimpPart(params, parts.first(), name);
                }
                else
                {
                    params["part_name"] = parts.first();
                }
            }
        }
        if (kind == "cad_operation")
        {
            auto live = liveOperations(items, items.size());
            if (type == "StepImport")
            {
                auto file = FileDialog::getOpenFileName(this, t("Select STEP file", "选择 STEP 文件"), m_base,
                                                        "STEP (*.stp *.step *.STP *.STEP)");
                if (file.isEmpty())
                {
                    return;
                }
                QFile input(file);
                if (!input.open(QIODevice::ReadOnly) || !input.size())
                {
                    QMessageBox::warning(this, t("STEP import failed", "STEP 导入失败"), input.errorString());
                    return;
                }
                params.remove("file");
                params["filename"] = QFileInfo(file).fileName();
                params["data"] = QString::fromLatin1(input.readAll().toBase64());
            }
            else if (params.contains("object_id") || params.contains("input_id"))
            {
                const bool boolean = params.contains("object_id");
                if (live.size() < (boolean ? 2 : 1))
                {
                    QMessageBox::information(
                        this, t("CAD operation", "CAD 操作"),
                        boolean
                            ? t("Boolean operations need two unconsumed features.", "布尔运算需要两个未被消耗的特征。")
                            : t("Add an unconsumed feature first.", "请先添加一个未被消耗的特征。"));
                    return;
                }
                for (const auto &key : boolean ? QStringList{"object_id", "tool_id"} : QStringList{"input_id"})
                {
                    const auto target = key == "object_id" ? t("Object feature", "对象特征")
                                        : key == "tool_id" ? t("Tool feature", "工具特征")
                                                           : t("Input feature", "输入特征");
                    const auto id = QInputDialog::getItem(
                        this, boolean ? t("Boolean operation", "布尔运算") : t("Transform", "变换"), target, live, 0,
                        false);
                    if (id.isEmpty())
                    {
                        return;
                    }
                    live.removeAll(id);
                    params[key] = id;
                }
            }
        }
        next["params"] = params;
        items.append(next);
        auto document = put(m_document, target, items);
        if (kind == "surface")
        {
            document = remapSurfaces(document, m_path, -1, -1, m_base);
        }
        if (!spec(kind, type)["amplitudes"].toArray().empty())
        {
            const auto steps = section(document, "steps") + "/params/step_values";
            auto values = get(document, steps).toObject();
            for (const auto &id : values.keys())
            {
                auto row = values.value(id).toObject();
                row[name] = loadDefaults(type);
                values[id] = row;
            }
            document = put(document, steps, values);
        }
        commit(document, t("Add ", "添加 ") + (type.isEmpty() ? name : type),
               child(target, QString::number(items.size() - 1)));
    }

    void DefinitionEditor::addCase()
    {
        const auto target = section(m_document, "steps") + "/params/step_values";
        auto cases = get(m_document, target).toObject();
        const QString name = uniqueName(cases.keys(), "load_case_");
        QJsonObject values;
        for (const QJsonValue load : get(m_document, section(m_document, "loads") + "/children").toArray())
        {
            const auto entries = loadDefaults(typeName(load.toObject()));
            if (!entries.isEmpty())
            {
                values[load["name"].toString()] = entries;
            }
        }
        cases.insert(name, values);
        commit(put(m_document, target, cases), t("Add ", "添加 ") + name, child(target, name));
    }

    QLineEdit *DefinitionEditor::nameEditor(const QString &path, const QString &family, const QString &oldName)
    {
        auto *line = new QLineEdit(oldName);
        line->setObjectName("name");
        connect(line, &QLineEdit::editingFinished, this,
                [=, this]
                {
                    if (!m_rendering && line->isVisible() && line->text() != oldName)
                    {
                        auto next = line->text().trimmed();
                        line->setText(oldName);
                        if (!next.isEmpty())
                        {
                            renameItem(path, family, oldName, next);
                        }
                    }
                });
        return line;
    }

    void DefinitionEditor::renameItem(const QString &path, const QString &family, const QString &oldName,
                                      const QString &input)
    {
        const QString name = input.isNull() ? QInputDialog::getText(this, t("Rename", "重命名"), t("Name", "名称"),
                                                                    QLineEdit::Normal, oldName)
                                                  .trimmed()
                                            : input;
        if (name.isEmpty() || name == oldName)
        {
            return;
        }
        auto used = family == "variable" ? get(m_document, path.section('/', 0, -2)).toObject().keys()
                                         : names(m_document, family);
        if (used.contains(name, Qt::CaseInsensitive) ||
            (family == "variable" &&
             !QRegularExpression("^(?!term_[0-9]+$)[A-Za-z_][A-Za-z0-9_]*$").match(name).hasMatch()))
        {
            QMessageBox::warning(this, t("Rename", "重命名"), t("Invalid or duplicate name.", "名称无效或重复。"));
            return;
        }
        auto doc = definition::rename(m_document, family, oldName, name);
        QString selection = m_path;
        if (family == "case" || family == "variable")
        {
            selection = child(path.section('/', 0, -2), name);
        }
        else
        {
            doc = put(doc, path + "/name", name);
            if (family == "cad_operation")
            {
                doc = put(doc, path + "/params/operation_id", name);
            }
        }
        auto order = m_order;
        if (family == "case")
        {
            order.replaceInStrings(QRegularExpression("^" + QRegularExpression::escape(oldName) + "$"), name);
        }
        commit(doc, oldName + " → " + name, selection, true, order);
    }

    void DefinitionEditor::removeItem()
    {
        if (m_path.contains("/step_values/"))
        {
            deleteCases(m_tree->currentItem()->data(0, Qt::UserRole + 1).toString());
            return;
        }
        if (m_path.contains("/objective_terms/") || m_path.contains("/metrics_terms/") ||
            m_path.contains("/objective_function/variables/"))
        {
            deleteCases({}, m_path);
            return;
        }
        const auto node = get(m_document, m_path);
        auto document = put(m_document, m_path, QJsonValue::Undefined);
        const QString name = node["name"].toString();
        const auto kind = node["kind"].toString();
        QStringList dependencies;
        if (kind == "surface")
        {
            const auto parent = m_path.section('/', 0, -3);
            const auto part = get(m_document, parent);
            const auto surface = m_tree->currentItem()->data(0, Qt::UserRole + 1).toString().section('_', -1).toInt();
            for (const QJsonValue cfg : get(m_document, section(m_document, "updater") + "/params/geometry").toArray())
            {
                if (cfg["part_name"] != part["name"])
                {
                    continue;
                }
                for (const QJsonValue rule : cfg["symmetry_constraints"].toArray())
                {
                    if (rule["surface_index"] == surface || rule["related_surface_index"] == surface)
                    {
                        dependencies << rule["type"].toString();
                    }
                }
            }
            document = remapSurfaces(document, parent, surface, -1, m_base);
        }
        else if (kind == "part" || kind == "material" || kind == "instance" || kind == "fea_component")
        {
            if (kind == "part" || kind == "material")
            {
                const auto path =
                    section(m_document, "updater") + (kind == "part" ? "/params/geometry" : "/params/materials");
                const auto items = get(m_document, path).toArray();
                for (int i = 0; i < items.size(); ++i)
                {
                    if (items.at(i)[kind == "part" ? "part_name" : "material_name"] == name)
                    {
                        dependencies << titleFor(path + "/" + QString::number(i));
                    }
                }
            }
            document = removeComponentReferences(document, node.toObject());
        }
        if (!dependencies.isEmpty() &&
            QMessageBox::question(this, t("Delete bound objects", "删除绑定对象"),
                                  t("Removing %1 will also delete the following bound objects:\n%2\nContinue?",
                                    "删除“%1”将同时删除以下绑定对象：\n%2\n是否继续？")
                                      .arg(titleFor(m_path), dependencies.join('\n'))) != QMessageBox::Yes)
        {
            return;
        }
        commit(document, t("Delete item", "删除项目"),
               m_tree->currentItem()->parent()->data(0, Qt::UserRole).toString());
    }

    void DefinitionEditor::duplicateItem()
    {
        const auto source = get(m_document, m_path).toObject();
        const QString parent = m_path.section('/', 0, -2);
        const QString kind = source["kind"].toString();
        auto data = source;
        const auto original = m_tree->currentItem()->data(0, Qt::UserRole + 1).toString();
        const auto name = uniqueName(names(m_document, kind.isEmpty() ? "case" : kind), original + "_");
        if (kind.isEmpty())
        {
            const auto path = child(parent, name);
            commit(put(m_document, path, source), t("Duplicate ", "复制 ") + original, path);
            return;
        }
        if (kind != "surface")
        {
            data["name"] = name;
        }
        if (kind == "cad_operation")
        {
            data = put(data, "/params/operation_id", name);
        }
        if (kind == "part")
        {
            auto children = data.value("children").toArray();
            int i = 1;
            for (qsizetype j = 0; j < children.size(); ++j)
            {
                auto sub = children.at(j).toObject();
                if (sub["kind"] == "instance")
                {
                    sub["name"] = name + "-" + QString::number(i++);
                    children[j] = sub;
                }
            }
            data["children"] = children;
        }
        auto entries = get(m_document, parent).toArray();
        entries.append(data);
        auto document = put(m_document, parent, entries);
        if (kind == "surface")
        {
            document = remapSurfaces(document, parent.section('/', 0, -2), -1, -1, m_base);
        }
        if (kind == "fea_component")
        {
            const auto cases = section(document, "steps") + "/params/step_values";
            for (const auto &id : m_order)
            {
                const auto values = get(document, child(child(cases, id), original));
                if (values.isArray())
                {
                    document = put(document, child(child(cases, id), name), values);
                }
            }
        }
        commit(document, t("Duplicate ", "复制 ") + original, child(parent, QString::number(entries.size() - 1)));
    }

    void DefinitionEditor::moveItem(int delta)
    {
        const auto parent = m_path.section('/', 0, -2);
        auto siblings = get(m_document, parent).toArray();
        if (m_path.contains("/step_values/"))
        {
            auto order = m_order;
            const auto from = order.indexOf(m_tree->currentItem()->data(0, Qt::UserRole + 1).toString());
            if (from >= 0 && from + delta >= 0 && from + delta < order.size())
            {
                order.move(from, from + delta);
                commit(m_document, t("Reorder", "调整顺序"), m_path, true, order);
            }
            return;
        }
        const int from = m_path.section('/', -1).toInt();
        int to = from + delta;
        while (parent.endsWith("/children") && to >= 0 && to < siblings.size() &&
               siblings.at(to)["kind"] != siblings.at(from)["kind"])
        {
            to += delta;
        }
        if (to < 0 || to >= siblings.size())
        {
            return;
        }
        const auto value = siblings.takeAt(from);
        siblings.insert(to, value);
        auto document = put(m_document, parent, siblings);
        if (parent.endsWith("/objective_terms"))
        {
            const auto path = parent.section('/', 0, -2) + "/objective_function/expression";
            const auto text = get(document, path).toString();
            // Keep a customized sign attached to its original objective after moving a card.
            if (!text.isEmpty() && text != objectiveNames(get(document, parent.section('/', 0, -2))).join(" + "))
            {
                auto swapped = text;
                static const QRegularExpression symbol(R"(\bterm_([0-9]+)\b)");
                auto matches = symbol.globalMatch(text);
                qsizetype offset = 0;
                while (matches.hasNext())
                {
                    const auto match = matches.next();
                    const int index = match.captured(1).toInt();
                    if (index == from || index == to)
                    {
                        const auto replacement = QString::number(index == from ? to : from);
                        swapped.replace(match.capturedStart(1) + offset, match.capturedLength(1), replacement);
                        offset += replacement.size() - match.capturedLength(1);
                    }
                }
                document = put(document, path, swapped);
            }
        }
        if (value["kind"] == "surface")
        {
            const auto first = m_tree->currentItem()->data(0, Qt::UserRole + 1).toString().section('_', -1).toInt();
            document = remapSurfaces(document, parent.section('/', 0, -2), first, first + delta, m_base);
        }
        commit(document, t("Reorder", "调整顺序"), child(parent, QString::number(to)));
    }

}
