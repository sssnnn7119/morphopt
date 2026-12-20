#include "definition_editor.h"
#include "../model/definition.h"

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QScrollArea>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace morphopt::ui
{
    using namespace definition;

    namespace
    {
        QStringList targetPaths(const QJsonObject &document, bool material, const QString &current = {})
        {
            QStringList paths;
            const QString group = material ? "materials" : "geometry", key = material ? "material_name" : "part_name";
            const auto root = section(document, group) + "/children";
            const auto items = get(document, root).toArray();
            const auto configs = get(document, section(document, "updater") + "/params/" + group).toArray();
            for (int i = 0; i < items.size(); ++i)
            {
                const auto type = typeName(items.at(i).toObject());
                if (material ? type != "SIMP_BSPFieldMaterials" : !type.endsWith("BoundaryPart"))
                {
                    continue;
                }
                const auto name = items.at(i)["name"].toString();
                bool used = false;
                for (const QJsonValue config : configs)
                {
                    if (config[key] == name && name != current)
                    {
                        used = true;
                    }
                }
                if (!used)
                {
                    paths.append(child(root, QString::number(i)));
                }
            }
            return paths;
        }

        QJsonObject targetPart(const QJsonObject &doc, const QString &path)
        {
            const auto config = get(doc, path);
            auto target = config["part_name"].toString();
            if (config["material_name"].isString())
            {
                for (const QJsonValue entry : get(doc, section(doc, "materials") + "/children").toArray())
                {
                    if (entry["name"] == config["material_name"])
                    {
                        target = entry["params"]["part_name"].toString();
                    }
                }
            }
            for (const QJsonValue entry : get(doc, section(doc, "geometry") + "/children").toArray())
            {
                if (entry["name"] == target)
                {
                    return entry.toObject();
                }
            }
            return {};
        }

        QStringList surfaces(const QJsonObject &part)
        {
            QStringList types;
            for (const QJsonValue entry : part["children"].toArray())
            {
                if (entry["kind"] == "surface")
                {
                    types.append(typeName(entry.toObject()));
                }
            }
            return types;
        }

        QString familyOf(const QString &key)
        {
            if (key == "symmetry_constraints")
            {
                return "surface_constraint";
            }
            return key == "constraints" ? "penalty_term" : "objective_term";
        }
    }

    void DefinitionEditor::updaterTargets(QMenu *menu)
    {
        for (bool material : {false, true})
        {
            for (const auto &path : targetPaths(m_document, material))
            {
                auto target = get(m_document, path + "/name").toString();
                menu->addAction(titleFor(path), this, [this, target, material] { addUpdater(target, material); });
            }
        }
        if (menu->isEmpty())
        {
            menu->addAction(t("No available targets", "没有尚未配置优化器的可更新组件"))->setEnabled(false);
        }
    }

    void DefinitionEditor::updaterOptions(QMenu *menu, const QString &path, bool material)
    {
        const auto key = path.section('/', -1);
        const auto family = familyOf(key);
        const auto rules = key == "symmetry_constraints";
        for (const QJsonValue name : spec("ordered", family)["keys"].toArray())
        {
            const auto type = name.toString();
            const auto meta = spec(family, type);
            const bool density =
                QStringList{"Sensitivity", "QuadraticSensitivity", "DensityFieldMinimize", "MinValue", "MaxValue",
                            "VolFrac"}
                    .contains(type);
            if (meta["hidden"].toBool() || (!rules && density != material))
            {
                continue;
            }
            const auto title = label(meta["label"]) + " [" + meta["class"].toString(type) + "]";
            menu->addAction(title, this,
                            [=, this]
                            {
                                const auto part = targetPart(m_document, path.section('/', 0, -2));
                                const auto types = surfaces(part);
                                auto params = defaults(family, type);
                                if (type == "Distance")
                                {
                                    QJsonArray matrix, row;
                                    for (int i = 0; i < types.size(); ++i)
                                    {
                                        row.append(2.5);
                                    }
                                    for (int i = 0; i < types.size(); ++i)
                                    {
                                        matrix.append(row);
                                    }
                                    params["min_distance"] = matrix;
                                }
                                if (type == "VolFrac")
                                {
                                    const auto sets = partSets(part, m_base);
                                    if (sets.elements.size() == 1)
                                    {
                                        params["elementname"] = sets.elements.first();
                                    }
                                }
                                QJsonObject item{{"type", type}, {"params", params}};
                                if (rules)
                                {
                                    const auto prefix = type.startsWith("Bsp") ? "bsp_" : "cpgeo_";
                                    int count = 0;
                                    for (const auto &id : types)
                                    {
                                        if (id.startsWith(prefix))
                                        {
                                            ++count;
                                        }
                                    }
                                    const bool related = type.endsWith("Relation");
                                    if (count < (related ? 2 : 1))
                                    {
                                        QMessageBox::information(this, title,
                                                                 t("No compatible surface", "没有兼容的曲面"));
                                        return;
                                    }
                                    item["surface_index"] = QJsonValue::Null;
                                    if (related)
                                    {
                                        item["related_surface_index"] = QJsonValue::Null;
                                    }
                                }
                                auto terms = get(m_document, path).toArray();
                                terms.append(item);
                                commit(put(m_document, path, terms), t("Add ", "添加 ") + title,
                                       child(path, QString::number(terms.size() - 1)));
                            });
        }
    }

    void DefinitionEditor::updater(const QString &path, bool material)
    {
        if (path == section(m_document, "updater"))
        {
            m_form->setContentsMargins(9, 9, 9, 9);
            auto *menu = collection(t("Optimization definition", "优化问题定义"));
            updaterTargets(menu);
            auto *hint =
                new QLabel(t("Select an updatable Part or material definition to create an updater. You can also "
                             "create it in the definition page or the model tree context menu. Each target manages its "
                             "objectives, symmetry constraints, and penalties independently.",
                             "选择一个可更新的 Part "
                             "或材料定义来创建优化器。也可以在对应定义页面或模型树右键菜单中创建。每个目标对象独立管理"
                             "目标项、对称约束和罚函数。"));
            hint->setWordWrap(true);
            hint->setMinimumHeight(66);
            hint->setProperty("textRole", "muted");
            m_form->addWidget(hint);
            m_form->addStretch();
            return;
        }

        auto *hint = new QLabel(t("Choose objective, geometry symmetry, and penalty constraints per sub-optimizer.",
                                  "为每个子优化器选择目标函数、几何对称约束和罚函数约束。"));
        hint->setProperty("textRole", "muted");
        m_form->addWidget(hint);
        auto *focus = new QLabel(t("Selected: ", "当前选择：") + titleFor(m_path));
        focus->setObjectName("updaterFocus");
        focus->setProperty("textRole", "accent");
        m_form->addWidget(focus);
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        auto *body = new QWidget;
        auto *layout = new QVBoxLayout(body);
        layout->setContentsMargins(4, 4, 4, 4);
        layout->setSpacing(8);
        auto *box = new QGroupBox(titleFor(path));
        auto *form = new QFormLayout(box);
        layout->addWidget(box);
        layout->addStretch();
        scroll->setWidget(body);
        m_form->addWidget(scroll, 1);
        const auto config = get(m_document, path);
        const auto key = m_path.section('/', 7, 7);
        const bool rules = key == "symmetry_constraints";
        if (key.isEmpty() || rules)
        {
            const QString fieldName = material ? "material_name" : "part_name";
            const auto current = config[fieldName].toString();
            auto *choose = new QComboBox;
            choose->setObjectName(fieldName);
            for (const auto &candidate : targetPaths(m_document, material, current))
            {
                choose->addItem(titleFor(candidate), get(m_document, candidate + "/name").toString());
            }
            choose->setCurrentIndex(choose->findData(current));
            connect(choose, &QComboBox::currentIndexChanged, this,
                    [=, this](int index)
                    {
                        if (index >= 0)
                        {
                            change(path + "/" + fieldName, choose->itemData(index).toString(), true);
                        }
                    });
            form->addRow(material ? t("Target material", "目标材料") : t("target Part", "目标 Part"), choose);
        }
        if (key.isEmpty())
        {
            field(form, path + "/max_step_iter", t("Maximum steps per solve", "每次子求解最大步数"),
                  {{"type", "int"}, {"minimum", 1}, {"default", 50}});
            field(form, path + "/max_step_length", t("Maximum update step length", "最大更新步长"),
                  {{"type", "float"}, {"minimum", 0.}, {"default", material ? 1.0 : 0.5}});
            auto *host = new QWidget;
            auto *stack = new QVBoxLayout(host);
            stack->setContentsMargins(0, 0, 0, 0);
            auto *chooser = new QComboBox;
            chooser->setObjectName("update_strategy");
            for (const QJsonValue entry : spec("ordered", "strategy")["keys"].toArray())
            {
                const auto id = entry.toString();
                if (!material || id == "FixedUpdate")
                {
                    chooser->addItem(label(spec("strategy", id)["label"]), id);
                }
            }
            auto strategy =
                config["update_strategy"]["type"].toString(material ? "FixedUpdate" : "AdaptiveShapeUpdate");
            chooser->setCurrentIndex(chooser->findData(strategy));
            connect(chooser, &QComboBox::currentIndexChanged, this,
                    [this, chooser, path](int index)
                    {
                        const auto type = chooser->itemData(index).toString();
                        change(path + "/update_strategy",
                               QJsonObject{{"type", type}, {"params", defaults("strategy", type)}}, true);
                    });
            stack->addWidget(chooser);
            auto *fields = new QFormLayout;
            fields->setLabelAlignment(Qt::AlignRight);
            objectFields(fields, path + "/update_strategy/params", "strategy", strategy);
            stack->addLayout(fields);
            form->addRow(t("Update strategy", "更新策略"), host);
            if (material)
            {
                field(form, path + "/if_update", t("Update material field", "更新材料场"),
                      {{"type", "bool"}, {"default", true}});
            }
            return;
        }

        auto *list = new QVBoxLayout;
        list->setSpacing(8);
        form->addRow(list);
        const auto family = familyOf(key);
        const auto target = path + "/" + key;
        auto *options = collection(rules                  ? t("Geometry symmetry constraints", "几何对称约束")
                                   : key == "constraints" ? t("Penalty constraints", "罚函数约束")
                                                          : t("Objective functions", "目标函数"),
                                   list);
        updaterOptions(options, target, material);
        const auto terms = config[key].toArray();
        const auto part = targetPart(m_document, path);
        const auto types = surfaces(part);
        for (int i = 0; i < terms.size(); ++i)
        {
            const auto id = target + "/" + QString::number(i);
            const auto type = terms.at(i)["type"].toString();
            auto *card = new QGroupBox(titleFor(id));
            auto *column = new QVBoxLayout(card);
            orderControls(column, id, i, terms.size());
            if (rules)
            {
                auto *references = new QFormLayout;
                for (const QString &ref : {"surface_index", "related_surface_index"})
                {
                    if (ref.startsWith("related") && !type.endsWith("Relation"))
                    {
                        continue;
                    }
                    auto *combo = new QComboBox;
                    combo->setObjectName(ref);
                    combo->addItem("", QVariant());
                    for (int j = 0; j < types.size(); ++j)
                    {
                        if (!types.at(j).startsWith(type.startsWith("Bsp") ? "bsp_" : "cpgeo_"))
                        {
                            continue;
                        }
                        combo->addItem("surface_" + QString::number(j) + " [" +
                                           spec("surface", types.at(j))["class"].toString() + "]",
                                       j);
                    }
                    combo->setCurrentIndex(qMax(0, combo->findData(terms.at(i)[ref].toInt(-1))));
                    if (combo->count() == 1)
                    {
                        combo->addItem(t("No compatible surface", "没有兼容的曲面"));
                        combo->setEnabled(false);
                    }
                    connect(combo, &QComboBox::currentIndexChanged, this,
                            [=, this](int row)
                            {
                                change(id + "/" + ref, row > 0 ? QJsonValue(combo->itemData(row).toInt())
                                                               : QJsonValue(QJsonValue::Null));
                            });
                    references->addRow(
                        ref.startsWith("related") ? t("Related surface", "关联曲面") : t("Surface", "应用曲面"), combo);
                }
                column->addLayout(references);
            }
            if (!spec(family, type)["fields"].toArray().isEmpty())
            {
                auto *params = new QFormLayout;
                if (type != "Distance")
                {
                    params->setLabelAlignment(Qt::AlignRight);
                }
                if (type == "Distance")
                {
                    field(params, id + "/params/min_distance",
                          t("Minimum distance matrix min_distance [[i][j]]", "最小距离矩阵 min_distance [[i][j]]"),
                          {{"type", "mat"}, {"size", static_cast<int>(types.size())}});
                }
                else if (type == "VolFrac")
                {
                    for (const QJsonValue entry : spec(family, type)["fields"].toArray())
                    {
                        auto info = entry.toObject();
                        if (entry["key"] == "elementname")
                        {
                            auto elements = partSets(part, m_base).elements;
                            elements.prepend("");
                            info["choices"] = QJsonArray::fromStringList(elements);
                        }
                        field(params, id + "/params/" + entry["key"].toString(), label(entry["label"]), info);
                    }
                }
                else
                {
                    objectFields(params, id + "/params", family, type);
                }
                column->addLayout(params);
            }
            trackCard(card, id);
            list->addWidget(card);
            if (m_path == id)
            {
                QTimer::singleShot(0, card, [scroll, card] { scroll->ensureWidgetVisible(card, 10, 10); });
            }
        }
    }
}
