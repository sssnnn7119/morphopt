#include "definition_editor.h"
#include "../model/definition.h"

#include <QComboBox>
#include <QEvent>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace morphopt::ui
{
    using namespace definition;

    QString DefinitionEditor::titleFor(const QString &path) const
    {
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        {
            if ((*it)->data(0, Qt::UserRole).toString() == path)
            {
                return (*it)->text(0);
            }
        }
        return {};
    }

    void DefinitionEditor::selectPath(const QString &path)
    {
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        {
            if ((*it)->data(0, Qt::UserRole).toString() == path)
            {
                m_tree->setCurrentItem(*it);
                m_tree->scrollToItem(*it);
                m_tabs->setCurrentIndex(0);
                return;
            }
        }
    }

    void DefinitionEditor::trackCard(QWidget *card, const QString &path)
    {
        card->setObjectName(path);
        card->setProperty("collectionSelected", m_path == path);
        card->installEventFilter(this);
        for (auto *widget : card->findChildren<QWidget *>())
        {
            widget->installEventFilter(this);
        }
    }

    void DefinitionEditor::focusCard(const QString &path)
    {
        if (m_path == path || path.isEmpty() || m_rendering)
        {
            return;
        }
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        {
            if ((*it)->data(0, Qt::UserRole).toString() != path)
            {
                continue;
            }
            const QSignalBlocker block(m_tree);
            m_tree->setCurrentItem(*it);
            m_path = path;
            m_coalescing.clear();
            for (auto *box : m_scroll->widget()->findChildren<QGroupBox *>())
            {
                if (!box->property("collectionSelected").isValid())
                {
                    continue;
                }
                bool selected = box->objectName() == path;
                if (box->property("collectionSelected").toBool() != selected)
                {
                    box->setProperty("collectionSelected", selected);
                    box->style()->unpolish(box);
                    box->style()->polish(box);
                    box->update();
                }
            }
            if (auto *focus = m_scroll->widget()->findChild<QLabel *>("updaterFocus"))
            {
                focus->setText(t("Selected: ", "当前选择：") + (*it)->text(0));
            }
            emit selectionChanged((*it)->data(0, Qt::UserRole + 1).toString());
            return;
        }
    }

    bool DefinitionEditor::eventFilter(QObject *watched, QEvent *event)
    {
        if (event->type() == QEvent::FocusIn || event->type() == QEvent::MouseButtonPress)
        {
            for (auto *node = watched; node && node != this; node = node->parent())
            {
                if (node->property("collectionSelected").isValid())
                {
                    focusCard(node->objectName());
                    break;
                }
            }
        }
        return QWidget::eventFilter(watched, event);
    }

    void DefinitionEditor::addOptions(QMenu *menu, const QString &owner, const QString &family, bool treeMenu)
    {
        const auto append = [this, owner, family](const QString &type)
        {
            focusCard(owner);
            addNode(family, type);
        };
        const auto titleForType = [this, family](const QString &type)
        {
            const auto meta = spec(family, type);
            auto title = label(meta["label"]);
            const auto className = meta["class"].toString();
            if (title != className && !className.isEmpty())
            {
                title += " [" + className + "]";
            }
            return title;
        };
        if (family != "cad_operation")
        {
            for (const QJsonValue type : spec("ordered", family)["keys"].toArray())
            {
                const auto name = type.toString();
                if (!spec(family, name)["hidden"].toBool())
                {
                    menu->addAction(titleForType(name), this, [append, name] { append(name); })->setData(name);
                }
            }
            return;
        }
        // Cards open a feature picker. The tree exposes each operation directly in a submenu.
        const auto group = [&](const QString &caption, const QString &title, const QStringList &types)
        {
            QStringList labels;
            for (const auto &type : types)
            {
                labels << titleForType(type);
            }
            if (treeMenu)
            {
                auto *sub = menu->addMenu(title);
                for (qsizetype i = 0; i < types.size(); ++i)
                {
                    sub->addAction(labels.at(i), this, [append, type = types.at(i)] { append(type); });
                }
            }
            else
            {
                menu->addAction(caption, this,
                                [this, append, title, types, labels]
                                {
                                    const auto choice =
                                        QInputDialog::getItem(this, title, t("Type", "类型"), labels, 0, false);
                                    if (!choice.isEmpty())
                                    {
                                        append(types.at(labels.indexOf(choice)));
                                    }
                                });
            }
        };
        group(t("Primitive", "基本体"), t("Add primitive", "添加基本体"),
              {"Box", "Wedge", "Cylinder", "Sphere", "Cone", "Torus"});
        group(t("Boolean", "布尔运算"),
              treeMenu ? t("Add Boolean", "添加布尔运算") : t("Add Boolean operation", "添加布尔运算"),
              {"Fuse", "Cut", "Intersect"});
        group(t("Transform", "变换"), t("Add transform", "添加变换"), {"Translate", "Rotate", "Dilate", "Mirror"});
        menu->addAction(treeMenu ? t("Import STEP…", "导入 STEP…") : t("Import STEP", "导入 STEP"), this,
                        [append] { append("StepImport"); });
    }

    void DefinitionEditor::orderControls(QVBoxLayout *layout, const QString &path, int index, int count,
                                         bool allowDelete)
    {
        auto *actions = new QHBoxLayout;
        actions->addStretch();
        for (int delta : {-1, 1})
        {
            auto *move = action(delta < 0 ? "↑" : "↓",
                                [this, path, delta]
                                {
                                    focusCard(path);
                                    moveItem(delta);
                                });
            move->setFixedWidth(32);
            move->setEnabled(index + delta >= 0 && index + delta < count);
            move->setToolTip(delta < 0 ? t("Move up", "上移") : t("Move down", "下移"));
            actions->addWidget(move);
        }
        auto *remove = action(
            t("Delete", "删除"),
            [this, path]
            {
                focusCard(path);
                removeItem();
            },
            true);
        remove->setEnabled(allowDelete);
        actions->addWidget(remove);
        layout->addLayout(actions);
    }

    void DefinitionEditor::addUpdater(const QString &target, bool material)
    {
        const auto path = section(m_document, "updater") + (material ? "/params/materials" : "/params/geometry");
        auto configs = get(m_document, path).toArray();
        const QString strategy = material ? "FixedUpdate" : "AdaptiveShapeUpdate";
        QJsonObject config{
            {material ? "material_name" : "part_name", target},
            {"max_step_iter", 50},
            {"max_step_length", material ? 1.0 : 0.5},
            {"update_strategy", QJsonObject{{"type", strategy}, {"params", defaults("strategy", strategy)}}},
            {"objective_functions", QJsonArray{QJsonObject{{"type", material ? "Sensitivity" : "ShapeDerivative"},
                                                           {"params", QJsonObject{}}}}},
            {"constraints", QJsonArray{}}};
        if (material)
        {
            config["if_update"] = true;
        }
        else
        {
            config["symmetry_constraints"] = QJsonArray{};
        }
        QJsonArray constraints;
        QString partName = target;
        if (material)
        {
            for (const QJsonValue item : get(m_document, section(m_document, "materials") + "/children").toArray())
            {
                if (item["name"] == target)
                {
                    partName = item["params"]["part_name"].toString();
                }
            }
        }
        QJsonObject part;
        for (const QJsonValue entry : get(m_document, section(m_document, "geometry") + "/children").toArray())
        {
            if (entry["name"] == partName)
            {
                part = entry.toObject();
            }
        }
        for (const auto &kind : material ? QStringList{"MinValue", "MaxValue", "VolFrac"}
                                         : QStringList{"Fairness", "Distance", "Cylinder"})
        {
            auto values = defaults("penalty_term", kind);
            if (kind == "VolFrac")
            {
                const auto elements = partSets(part, m_base).elements;
                if (elements.size() == 1)
                {
                    values["elementname"] = elements.first();
                }
            }
            if (kind == "Distance")
            {
                QJsonArray row, matrix;
                for (const QJsonValue item : part.value("children").toArray())
                {
                    if (item["kind"] == "surface")
                    {
                        row.append(2.5);
                    }
                }
                for (int j = 0; j < row.size(); ++j)
                {
                    matrix.append(row);
                }
                values["min_distance"] = matrix;
            }
            constraints.append(QJsonObject{{"type", kind}, {"params", values}});
        }
        config["constraints"] = constraints;
        configs.append(config);
        commit(put(m_document, path, configs), t("Add updater", "添加优化器"),
               child(path, QString::number(configs.size() - 1)));
    }

    int DefinitionEditor::faceCount(const QJsonObject &part) const
    {
        if (typeName(part) != "CADPart")
        {
            return 0;
        }
        const auto id = part["name"].toString();
        if (m_faceCounts.contains(id))
        {
            return m_faceCounts.value(id);
        }
        int count = 0;
        QStringList instances;
        for (const QJsonValue node : part["children"].toArray())
        {
            if (node["kind"] == "instance")
            {
                instances << node["name"].toString();
            }
        }
        for (const QJsonValue node : get(m_document, section(m_document, "loads") + "/children").toArray())
        {
            const auto params = node["params"];
            for (const QString &suffix : {"", "1", "2"})
            {
                if (!instances.contains(params["instance_name" + suffix].toString()))
                {
                    continue;
                }
                for (const QString &name :
                     {params["surface_name" + suffix].toString(), params["set_nodes_name"].toString()})
                {
                    if (name.startsWith("face_"))
                    {
                        count = qMax(count, 1 + name.section('_', 1, 1).toInt());
                    }
                }
            }
        }
        return count;
    }

    QWidget *DefinitionEditor::partSetsList(const QString &path)
    {
        auto *view = new QTreeWidget;
        view->setObjectName("partSets");
        view->setMinimumHeight(120);
        view->setMaximumHeight(260);
        view->setHeaderLabel(t("Sets (click to highlight)", "集合（点击以高亮显示）"));
        const auto part = get(m_document, path).toObject();
        const auto sets = partSets(part, m_base, faceCount(part));
        for (bool nodes : {false, true})
        {
            const auto &names = nodes ? sets.nodes : sets.surfaces;
            auto *group = new QTreeWidgetItem(
                view, {(nodes ? t("Node sets (%1)", "节点集（%1）") : t("Surface sets (%1)", "表面集合（%1）"))
                           .arg(names.size())});
            for (const auto &name : names)
            {
                auto *entry = new QTreeWidgetItem(group, {name});
                entry->setData(0, Qt::UserRole, nodes ? "node" : "surface");
            }
            group->setExpanded(true);
        }
        auto select = [this, id = part["name"].toString()](QTreeWidgetItem *entry)
        {
            const auto kind = entry ? entry->data(0, Qt::UserRole).toString() : QString();
            emit partSetSelected(id, kind, kind.isEmpty() ? QString() : entry->text(0));
        };
        connect(view, &QTreeWidget::currentItemChanged, this, select);
        connect(view, &QTreeWidget::itemPressed, this,
                [view, select](QTreeWidgetItem *item)
                {
                    if (view->currentItem() == item)
                    {
                        select(item);
                    }
                });
        return view;
    }

    void DefinitionEditor::properties(QVBoxLayout *layout, const QString &path, const QString &kind)
    {
        auto *body = new QWidget;
        body->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
        auto *form = new QFormLayout(body);
        form->setLabelAlignment(Qt::AlignRight);
        form->setContentsMargins(8, 4, 8, 4);
        form->setVerticalSpacing(6);
        const auto data = get(m_document, path);
        const auto name = kind == "case" ? titleFor(path).section(" [LoadCase]", 0, 0) : data["name"].toString();
        if (kind != "surface" && kind != "cad_operation")
        {
            auto caption = kind == "part"       ? t("Part name", "部件名称")
                           : kind == "instance" ? t("Instance name", "实例名称")
                           : kind == "material" ? t("Material name", "材料名称")
                           : kind == "case"     ? t("Load case name", "工况名称")
                                                : t("Component name", "组件名称");
            form->addRow(caption, nameEditor(path, kind, name));
        }
        auto *fields = new QFormLayout;
        fields->setLabelAlignment(Qt::AlignRight);
        fields->setVerticalSpacing(6);
        form->addRow(fields);
        if (kind == "case")
        {
            for (const QJsonValue component : get(m_document, section(m_document, "loads") + "/children").toArray())
            {
                auto id = component["name"].toString();
                auto specs = spec("fea_component", typeName(component.toObject()))["values"].toArray();
                for (int k = 0; k < specs.size(); ++k)
                {
                    auto info = specs.at(k).toObject();
                    field(fields, child(path, id) + "/" + QString::number(k), id + " · " + label(info["label"]), info);
                }
            }
        }
        else
        {
            objectFields(fields, path + "/params", kind, typeName(data.toObject()));
        }
        layout->addWidget(body);
    }

    void DefinitionEditor::partChildren(QVBoxLayout *layout, const QString &path, const QString &family)
    {
        auto *group = new QGroupBox;
        auto *column = new QVBoxLayout(group);
        const bool instances = family == "instance";
        if (instances)
        {
            auto *header = new QHBoxLayout;
            auto *title = new QLabel(t("Instances", "实例"));
            title->setProperty("textRole", "sectionHeading");
            header->addWidget(title);
            header->addStretch();
            header->addWidget(action(t("Add", "添加"),
                                     [this, path]
                                     {
                                         focusCard(path);
                                         addNode("instance", {});
                                     }));
            column->addLayout(header);
        }
        else
        {
            auto *menu = collection(family == "surface" ? t("Boundary surfaces", "边界曲面")
                                                        : t("CAD feature history", "CAD 特征历史"),
                                    column);
            addOptions(menu, path, family);
        }
        const auto children = get(m_document, path + "/children").toArray();
        QStringList paths;
        for (int i = 0; i < children.size(); ++i)
        {
            if (children.at(i)["kind"] == family)
            {
                paths << path + "/children/" + QString::number(i);
            }
        }
        for (int i = 0; i < paths.size(); ++i)
        {
            const auto &key = paths.at(i);
            auto *card = new QGroupBox(titleFor(key));
            auto *contents = new QVBoxLayout(card);
            orderControls(contents, key, i, paths.size(), !instances || paths.size() > 1);
            properties(contents, key, family);
            trackCard(card, key);
            column->addWidget(card);
        }
        layout->addWidget(group);
    }

    void DefinitionEditor::manager(const QString &mode, const QString &path)
    {
        const bool parts = mode == "geometry", materials = mode == "materials", loads = mode == "loads";
        const QString family = parts ? "part" : materials ? "material" : loads ? "fea_component" : "case";
        auto *menu = collection(parts       ? t("Parts", "部件定义")
                                : materials ? t("Materials", "材料")
                                : loads     ? t("Loads and boundary conditions", "载荷与边界条件")
                                            : t("Load cases", "载荷工况"));
        if (mode == "steps")
        {
            menu->addAction(t("Load case [LoadCase]", "载荷工况 [LoadCase]"), this, &DefinitionEditor::addCase);
        }
        else
        {
            addOptions(menu, path, family);
        }
        auto *hint =
            new QLabel(parts ? t("Select a part in the model tree to edit its instances, boundary surfaces and mesh.",
                                 "在模型树中选择部件，编辑实例位置、边界曲面和网格。")
                       : materials ? t("Select a material in the model tree to edit its properties and assignment.",
                                       "在模型树中选择材料以编辑属性和指派。")
                       : loads ? t("Add and configure loads, boundary conditions, reference points and couplings.",
                                   "在此添加并编辑载荷、边界条件、参考点和耦合。")
                               : t("Select a load case in the model tree to edit its name and load values. Cases are "
                                   "registered in list order.",
                                   "在模型树中选择工况接口，编辑其名称和各载荷参数。工况按列表顺序注册。"));
        hint->setWordWrap(true);
        hint->setProperty("textRole", "muted");
        m_form->addWidget(hint);
        if (mode == "steps")
        {
            const auto termsPath = section(m_document, "objective") + "/params/objective_terms";
            const auto terms = get(m_document, termsPath).toArray();
            QStringList links;
            for (int i = 0; i < terms.size(); ++i)
            {
                if (terms.at(i)["type"] == "workspace")
                {
                    links << t("<a href=\"%1\">Objective %1 · Workspace (click to configure)</a>: %2",
                               "<a href=\"%1\">目标 %1 · 工作空间（点击配置）</a>: %2")
                                 .arg(i)
                                 .arg(workspaceStatus(termsPath + "/" + QString::number(i)).toHtmlEscaped());
                }
            }
            if (!links.isEmpty())
            {
                auto *summary = new QLabel(links.join("<br>"));
                summary->setWordWrap(true);
                summary->setTextFormat(Qt::RichText);
                connect(summary, &QLabel::linkActivated, this,
                        [this, termsPath](const QString &index) { selectPath(termsPath + "/" + index); });
                m_form->addWidget(summary);
            }
        }
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        auto *body = new QWidget;
        auto *layout = new QVBoxLayout(body);
        layout->setContentsMargins(4, 4, 4, 4);
        layout->setSpacing(8);
        QStringList paths;
        if (mode == "steps")
        {
            for (const auto &name : m_order)
            {
                paths << child(path + "/params/step_values", name);
            }
        }
        else
        {
            const auto items = get(m_document, path + "/children").toArray();
            for (int i = 0; i < items.size(); ++i)
            {
                paths << path + "/children/" + QString::number(i);
            }
        }
        for (int i = 0; i < paths.size(); ++i)
        {
            const auto &target = paths.at(i);
            if ((parts || materials) && target != m_path && !m_path.startsWith(target + "/"))
            {
                continue;
            }
            const auto item = get(m_document, target).toObject();
            const auto type = typeName(item);
            const auto id = item["name"].toString();
            auto *card = new QGroupBox(titleFor(target));
            auto *column = new QVBoxLayout(card);
            if (parts || materials)
            {
                const bool updatable = type.endsWith("BoundaryPart") || type == "SIMP_BSPFieldMaterials";
                auto *row = new QHBoxLayout;
                auto *label = new QLabel(
                    parts
                        ? (updatable
                               ? t("Updatable: this Part provides shape design variables and can have an independent "
                                   "updater.",
                                   "可更新：此 Part 提供几何设计变量，可创建独立的优化器。")
                               : t("Fixed geometry: this Part has no shape design variables. Materials can still be "
                                   "optimized independently.",
                                   "固定几何：此 Part 不提供几何设计变量；材料设计仍可通过可更新的材料定义单独进行。"))
                        : (updatable ? t("Updatable: this material provides design variables and can have an "
                                         "independent updater.",
                                         "可更新：此材料定义提供设计变量，可创建独立的优化器。")
                                     : t("Fixed material: this material defines constitutive parameters without design "
                                         "variables.",
                                         "固定材料：此材料定义本构参数，不提供材料设计变量。")));
                label->setWordWrap(true);
                row->addWidget(label, 1);
                if (updatable)
                {
                    bool used = false;
                    for (const QJsonValue config :
                         get(m_document, section(m_document, "updater") + "/params/" + mode).toArray())
                    {
                        if (config[parts ? "part_name" : "material_name"] == id)
                        {
                            used = true;
                        }
                    }
                    auto *create = action(used ? t("Updater created", "已创建优化器")
                                               : t("Create updater for this component", "为此组件创建优化器"),
                                          [=, this] { addUpdater(id, materials); });
                    create->setEnabled(!used);
                    row->addWidget(create);
                }
                else if (type == "CADPart")
                {
                    row->addWidget(action(t("Convert to BoundaryPart", "转换为 BoundaryPart"),
                                          [this, target, id]
                                          {
                                              focusCard(target);
                                              emit convertCadRequested(id);
                                          }));
                    row->addWidget(action(t("Export STEP…", "导出 STEP…"),
                                          [this, target, id]
                                          {
                                              focusCard(target);
                                              emit exportCadRequested(id);
                                          }));
                }
                column->addLayout(row);
            }
            orderControls(column, target, i, paths.size(), !materials || paths.size() > 1);
            properties(column, target, family);
            if (parts)
            {
                column->addWidget(partSetsList(target));
                partChildren(column, target, "instance");
                if (type.endsWith("BoundaryPart"))
                {
                    partChildren(column, target, "surface");
                }
                if (type == "CADPart")
                {
                    partChildren(column, target, "cad_operation");
                }
            }
            trackCard(card, target);
            layout->addWidget(card);
        }
        if (layout->count() == 0)
        {
            layout->addWidget(new QLabel(paths.isEmpty()
                                             ? t("No items have been added.", "尚未添加项目。")
                                             : t("Select a part, load or material in the model tree to edit it.",
                                                 "在模型树中选择部件、载荷或材料以编辑。")));
        }
        layout->addStretch();
        scroll->setWidget(body);
        m_form->addWidget(scroll, 1);
        if (parts && paths.contains(m_path))
        {
            return;
        }
        if (auto *focus = body->findChild<QGroupBox *>(m_path))
        {
            QTimer::singleShot(0, focus, [scroll, focus] { scroll->ensureWidgetVisible(focus, 10, 10); });
        }
    }
}
