#include "definition_editor.h"
#include "../model/definition.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include "widgets/file_dialogs.h"
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QToolButton>
#include <QWidgetAction>
#include <QDoubleSpinBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QTableWidget>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cmath>

namespace morphopt::ui
{
    using namespace definition;

    void DefinitionEditor::editPage()
    {
        const auto pos = m_scroll->verticalScrollBar()->value();
        if (auto *previous = m_scroll->takeWidget())
        {
            previous->deleteLater();
        }
        auto *page = new QWidget;
        m_form = new QVBoxLayout(page);
        m_form->setContentsMargins(0, 0, 0, 0);
        m_form->setSpacing(6);
        const auto data = get(m_document, m_path);
        const auto kind = data["kind"].toString();
        const auto type = typeName(data.toObject());
        const auto params = m_path + "/params";
        const auto caption = m_tree->currentItem() ? m_tree->currentItem()->text(0) : QString("—");
        const auto objectiveRoot = section(m_document, "objective");
        const bool objectivePage =
            !objectiveRoot.isEmpty() && (m_path == objectiveRoot || m_path.startsWith(objectiveRoot + "/params/"));
        const auto rootPath = m_path == "@fea" ? section(m_document, "loads") : m_path.section('/', 0, 3);
        const auto mode = get(m_document, rootPath)["kind"].toString();
        const bool managed = mode == "loads" || mode == "steps" || mode == "geometry" || mode == "materials";
        const bool propertyPage = m_path.isEmpty() || m_path == "@params";
        if (!managed && mode != "updater" && kind != "problem")
        {
            auto *title = new QLabel(
                objectivePage ? label(spec("objective", "objective")["label"]) + " [ObjectiveFunction]" : caption);
            title->setTextFormat(Qt::PlainText);
            title->setProperty("textRole", "sectionHeading");
            m_form->addWidget(title);
        }
        if (kind == "problem")
        {
            m_form->setContentsMargins(9, 9, 9, 9);
            auto *controller = new QGroupBox(caption);
            m_form->addWidget(controller);
            auto *layout = new QVBoxLayout(controller);
            auto *form = new QFormLayout;
            layout->addLayout(form);
            field(form, "/label", t("Optimization name", "优化名称"));
            page->findChild<QLineEdit *>("label")->setFixedWidth(180);
            field(form, "/result_folder", t("Output folder", "输出路径"), {{"type", "folder"}});
            auto *device = new QComboBox;
            device->setObjectName("device");
            device->setEditable(true);
            device->setFixedWidth(150);
            device->addItems(devices());
            if (device->findText(m_device) < 0)
            {
                device->addItem(m_device);
            }
            device->setCurrentText(m_device);
            connect(device, &QComboBox::currentTextChanged, this, [this](const QString &value) { setDevice(value); });
            form->addRow(t("Device", "设备"), device);
            if (m_document.contains("variables"))
            {
                field(form, "/variables", t("Parameters", "参数"));
            }
        }
        else if (objectivePage)
        {
            objective(objectiveRoot + "/params");
        }
        else if (kind == "solver")
        {
            solver(params);
        }
        else if (managed)
        {
            manager(mode, rootPath);
        }
        else if (mode == "updater")
        {
            updater(m_path.section('/', 0, 6), m_path.contains("/materials/"));
        }
        else if (propertyPage)
        {
            auto *inner = new QScrollArea;
            inner->setWidgetResizable(true);
            auto *body = new QWidget;
            inner->setWidget(body);
            m_form->addWidget(inner, 1);
            auto *form = new QFormLayout(body);
            form->setContentsMargins(8, 4, 8, 4);
            form->setVerticalSpacing(6);
        }
        if (!managed && !propertyPage && kind != "solver" && mode != "updater")
        {
            m_form->addStretch();
        }
        m_scroll->setWidget(page);
        m_scroll->verticalScrollBar()->setValue(pos);
    }

    void DefinitionEditor::objectFields(QFormLayout *form, const QString &path, const QString &family,
                                        const QString &type)
    {
        const auto object = get(m_document, path).toObject();
        auto descriptions = spec(family, type)["fields"].toArray();
        if (type == "PenaltyDoF" && descriptions.size() == 3)
        {
            descriptions = {descriptions.at(2), descriptions.at(0), descriptions.at(1)};
        }
        const auto selected = defaults(family, type, object["material_model"].toString());
        auto extra = object.keys();
        for (const auto &key : {"type", "operation_type", "operation_id", "data"})
        {
            extra.removeAll(key);
        }
        for (const QJsonValue f : descriptions)
        {
            auto key = f["key"].toString();
            extra.removeAll(key);
            if (family == "material" && !selected.contains(key))
            {
                continue;
            }
            if (type == "PenaltyDoF" && key == "s")
            {
                const auto name = object["obj_name"].toString(), category = object["obj_type"].toString("auto");
                const auto target = child(path, "s");
                if (category != "instance" && names(m_document, "ReferencePoint").contains(name))
                {
                    field(form, target, t("Degree of freedom", "自由度"),
                          {{"type", "combo"}, {"choices", QJsonArray{0, 1, 2, 3, 4, 5}}, {"editable", false}});
                }
                else if (category != "rp" && names(m_document, "instance").contains(name))
                {
                    const int dof = object["s"].toInt();
                    auto *node = new QLineEdit(QString::number(dof / 3));
                    node->setObjectName("node_index");
                    form->addRow(t("Node index (zero-based)", "节点序号（从 0 开始）"), node);
                    connect(node, &QLineEdit::editingFinished, this,
                            [this, node, target]
                            {
                                bool ok = false;
                                const auto index = node->text().toInt(&ok);
                                const auto dof = get(m_document, target).toInt();
                                if (ok && index >= 0 && index <= 715827881)
                                {
                                    change(target, 3 * index + dof % 3);
                                }
                                else
                                {
                                    node->setText(QString::number(dof / 3));
                                }
                            });
                    auto *direction = new QComboBox;
                    direction->setObjectName("direction");
                    direction->addItems({"X", "Y", "Z"});
                    direction->setCurrentIndex(dof % 3);
                    form->addRow(t("Displacement direction", "位移方向"), direction);
                    connect(direction, &QComboBox::currentIndexChanged, this,
                            [this, target](int i) { change(target, 3 * (get(m_document, target).toInt() / 3) + i); });
                }
                continue;
            }
            if (type == "StepImport" && object.contains("data") && key == "file")
            {
                form->addRow(t("STEP file", "STEP 文件"), button(t("Replace embedded model…", "替换内嵌模型…"),
                                                                 [=, this]
                                                                 {
                                                                     auto file = FileDialog::getOpenFileName(
                                                                         this, t("Choose STEP", "选择 STEP 文件"),
                                                                         m_base, "STEP (*.step *.stp *.STEP *.STP)");
                                                                     if (file.isEmpty())
                                                                     {
                                                                         return;
                                                                     }
                                                                     auto next = object;
                                                                     next.remove("data");
                                                                     next["file"] = QDir(m_base).relativeFilePath(file);
                                                                     change(path, next, true);
                                                                 }));
                continue;
            }
            auto info = f.toObject();
            if (key == "material_model")
            {
                info["familyType"] = type;
            }
            field(form, child(path, key), label(f["label"]), info);
        }
        for (const auto &key : extra)
        {
            field(form, child(path, key), key);
        }
    }

    void DefinitionEditor::field(QFormLayout *form, const QString &path, const QString &caption,
                                 const QJsonObject &info)
    {
        const auto key = path.section('/', -1);
        auto value = get(m_document, path);
        if (value.isUndefined())
        {
            value = info.value("default");
        }
        const auto type = info["type"].toString();
        auto *text = new QLabel(caption);
        text->setToolTip(label(info["help"]) + "\n" + key);
        text->setTextFormat(Qt::PlainText);

        auto add = [&](QWidget *control)
        {
            control->setObjectName(key);
            control->setToolTip(text->toolTip());
            text->setBuddy(control);
            form->addRow(text, control);
        };
        if (type == "bool" || value.isBool())
        {
            auto *check = new QCheckBox;
            check->setChecked(value.toBool());
            connect(check, &QCheckBox::toggled, this,
                    [this, path, key](bool checked) { change(path, checked, key == "fix_end_caps"); });
            add(check);
            return;
        }
        if (type == "dofs")
        {
            auto *bar = new QHBoxLayout;
            int i = 0;
            for (const auto &axis : {"X", "Y", "Z", "Rx", "Ry", "Rz"})
            {
                auto *box = new QCheckBox(axis);
                box->setChecked(value.toArray().contains(i));
                bar->addWidget(box);
                connect(box, &QCheckBox::toggled, this,
                        [this, path, value, i](bool on)
                        {
                            auto current = get(m_document, path);
                            auto selected = (current.isUndefined() ? value : current).toArray();
                            QJsonArray result;
                            for (int j = 0; j < 6; ++j)
                            {
                                if (j == i ? on : selected.contains(j))
                                {
                                    result.append(j);
                                }
                            }
                            change(path, result);
                        });
                ++i;
            }
            bar->addStretch();
            form->addRow(text, bar);
            return;
        }
        if (type == "file" || type == "folder")
        {
            auto *bar = new QHBoxLayout;
            auto *line = new QLineEdit(value.toString());
            line->setObjectName(key);
            auto update = [this, path, key](const QString &next)
            {
                if (key != "mesh_file")
                {
                    change(path, next);
                    return;
                }
                if (get(m_document, path) == next)
                {
                    return;
                }
                auto params = path.section('/', 0, -2);
                auto data = get(m_document, params).toObject();
                const auto parts = inpParts(QDir(m_base).absoluteFilePath(next));
                data["mesh_file"] = next;
                data["inp_part_name"] = parts.size() == 1 ? parts.first().name : QString{};
                data["exterior_surface"] = "";
                change(params, data, true);
            };
            if (key == "mesh_file")
            {
                connect(line, &QLineEdit::editingFinished, this, [line, update] { update(line->text()); });
            }
            else
            {
                connect(line, &QLineEdit::textEdited, this, update);
            }
            bar->addWidget(line, 1);
            const QString filter = key == "path_stl"              ? "STL (*.stl *.STL)"
                                   : key == "mesh_file"           ? "Abaqus (*.inp *.INP)"
                                   : path.contains("/variables/") ? "Python (*.py)"
                                                                  : "STEP (*.step *.stp *.STEP *.STP)";
            auto *browse = button("…",
                                  [=, this]
                                  {
                                      const auto file =
                                          type == "folder" ? FileDialog::getExistingDirectory(this, caption, m_base)
                                                           : FileDialog::getOpenFileName(this, caption, m_base, filter);
                                      if (!file.isEmpty())
                                      {
                                          const auto relative = QDir(m_base).relativeFilePath(file);
                                          line->setText(relative);
                                          update(relative);
                                      }
                                  });
            browse->setText("…");
            browse->setFixedWidth(type == "folder" ? 30 : 28);
            bar->addWidget(browse);
            if (type == "file" && info.isEmpty())
            {
                bar->addWidget(button(t("Locate", "定位"),
                                      [this, line]
                                      {
                                          QDesktopServices::openUrl(QUrl::fromLocalFile(
                                              QFileInfo(QDir(m_base), line->text()).absolutePath()));
                                      }));
            }
            form->addRow(text, bar);
            return;
        }
        if (path.contains("/objective_terms/") && (key == "weight" || key == "target"))
        {
            auto *numeric = new QDoubleSpinBox;
            numeric->setDecimals(6);
            numeric->setRange(key == "weight" ? 0. : -1e6, 1e6);
            numeric->setKeyboardTracking(false);
            numeric->setValue(value.toDouble());
            connect(numeric, &QDoubleSpinBox::valueChanged, this,
                    [this, path](double number) { change(path, number); });
            add(numeric);
            return;
        }
        auto choices = info["choices"].toArray();
        QStringList namesList;
        const auto current = get(m_document, path.section('/', 0, -2));
        const auto parts = get(m_document, section(m_document, "geometry") + "/children").toArray();
        QJsonObject selectedPart;
        if (key == "part_name")
        {
            namesList = names(m_document, "part");
        }
        else if (key == "material_name")
        {
            namesList = names(m_document, "SIMP_BSPFieldMaterials");
        }
        else if (key.startsWith("instance_name"))
        {
            namesList = names(m_document, "instance");
        }
        else if (key == "reference_point" || key == "reference_point_name" || key.startsWith("rp_name"))
        {
            namesList = names(m_document, "ReferencePoint");
        }
        else if (key == "step" || key == "step_name")
        {
            namesList = m_order;
        }
        else if (key == "obj_name")
        {
            const auto category = current["obj_type"].toString("auto");
            if (category != "rp")
            {
                namesList << names(m_document, "instance");
            }
            if (category != "instance")
            {
                namesList << names(m_document, "ReferencePoint");
            }
        }
        else if (key == "input_id" || key == "object_id" || key == "tool_id")
        {
            namesList =
                liveOperations(get(m_document, path.section('/', 0, -4)).toArray(), path.section('/', -3, -3).toInt());
        }
        else if (key == "component")
        {
            namesList = {"ux", "uy", "uz", "rx", "ry", "rz"};
        }
        else if (key == "direction")
        {
            namesList = {"target", "maximize", "minimize"};
        }
        else if (key == "inp_part_name")
        {
            const auto mesh = get(m_document, path.section('/', 0, -2) + "/mesh_file").toString();
            for (const auto &entry : inpParts(QDir(m_base).absoluteFilePath(mesh)))
            {
                namesList << entry.name;
            }
        }
        else if (key.startsWith("surface_name") || key == "set_nodes_name" || key == "elementname" ||
                 key == "element_name" || (key == "exterior_surface" && type == "combo"))
        {
            const QString side = key.endsWith("1") ? "1" : key.endsWith("2") ? "2" : "";
            const auto instance = current["instance_name" + side].toString();
            if (key == "exterior_surface")
            {
                selectedPart = get(m_document, path.section('/', 0, -3)).toObject();
            }
            else
            {
                for (const QJsonValue part : parts)
                {
                    if (key == "elementname" && part["name"] == current["part_name"])
                    {
                        selectedPart = part.toObject();
                    }
                    for (const QJsonValue item : part["children"].toArray())
                    {
                        if (item["kind"] == "instance" && item["name"] == instance)
                        {
                            selectedPart = part.toObject();
                        }
                    }
                }
            }
            if (!selectedPart.isEmpty())
            {
                const auto sets = partSets(selectedPart, m_base, faceCount(selectedPart));
                namesList = key == "set_nodes_name"     ? sets.nodes
                            : key.startsWith("element") ? sets.elements
                                                        : sets.surfaces;
            }
        }
        if (type == "combo" && info["default"] == "" && !choices.contains(""))
        {
            choices.prepend("");
        }
        for (const auto &name : namesList)
        {
            if (!choices.contains(name))
            {
                choices.append(name);
            }
        }
        if ((type == "combo" || !choices.isEmpty()) && !value.isArray())
        {
            auto *combo = new QComboBox;
            const bool objectiveChoice = key == "component" || key == "direction" || key == "step" ||
                                         key == "step_name" || key == "reference_point" ||
                                         key == "reference_point_name";
            combo->setEditable(key != "obj_name" && !objectiveChoice && type == "combo" &&
                               info["editable"].toBool(true));
            combo->setMinimumWidth(0);
            combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            if (objectiveChoice && key != "direction")
            {
                combo->addItem(key == "component"       ? t("Select degree of freedom", "选择自由度")
                               : key.startsWith("step") ? t("Select load case", "选择工况")
                                                        : t("Select reference point", "选择参考点"),
                               "");
            }
            for (const QJsonValue option : choices)
            {
                auto name = option.toVariant().toString();
                if (!name.isEmpty() && (key.startsWith("rp_name") ||
                                        (key == "obj_name" && names(m_document, "ReferencePoint").contains(name))))
                {
                    name += " [ReferencePoint]";
                }
                else if (!name.isEmpty() && (key.startsWith("instance_name") || key == "obj_name"))
                {
                    name += " [Instance]";
                }
                else if (key == "obj_name")
                {
                    name = t("Select object", "请选择对象");
                }
                else if (key == "obj_type")
                {
                    name = name == "auto" ? t("Automatic", "自动")
                           : name == "rp" ? t("Reference point", "参考点")
                                          : t("Instance", "实例");
                }
                else if (key == "s" && current["type"] == "PenaltyDoF")
                {
                    const auto i = option.toInt();
                    const auto axis = QStringList{"X", "Y", "Z"}.at(i % 3);
                    name = (i < 3 ? t("%1 displacement · U%2", "%1 方向位移 · U%2")
                                  : t("Rotation about %1 · R%2", "绕 %1 轴转角 · R%2"))
                               .arg(axis, axis.toLower());
                }
                else if (key == "part_name" && !name.isEmpty())
                {
                    for (const QJsonValue part : parts)
                    {
                        if (part["name"] == name)
                        {
                            name += " [" + typeName(part.toObject()) + "]";
                            break;
                        }
                    }
                }
                else if (key == "elementname" && name.isEmpty())
                {
                    name = t("Select all", "全选");
                }
                else if (key.startsWith("element") && selectedPart.value("params")["mesh_order"].toInt() == 2)
                {
                    const QHash<QString, QString> higher{{"C3D4", "C3D10"}, {"C3D6", "C3D15"}, {"C3D8", "C3D20"}};
                    if (higher.contains(name))
                    {
                        name += " [" + higher[name] + "]";
                    }
                }
                if (key == "component" && name.size() == 2)
                {
                    name[0] = name[0].toUpper();
                    name += name.startsWith("R") ? t(" rotation", " 转动") : t(" translation", " 平移");
                }
                if (key == "direction")
                {
                    name = name == "target"     ? t("Match target", "达到目标值")
                           : name == "maximize" ? t("Maximize", "最大化")
                                                : t("Minimize", "最小化");
                }
                combo->addItem(name, option.toVariant());
            }
            const int index = combo->findData(value.toVariant());
            combo->setCurrentIndex(index);
            if (index < 0)
            {
                combo->setEditText(value.toVariant().toString());
            }
            connect(combo, &QComboBox::currentIndexChanged, this,
                    [=, this](int row)
                    {
                        if (row < 0)
                        {
                            return;
                        }
                        const auto next = combo->itemData(row).isValid() ? QJsonValue::fromVariant(combo->itemData(row))
                                                                         : QJsonValue(combo->itemText(row));
                        if (key == "obj_type" || key == "obj_name")
                        {
                            const auto target = path.section('/', 0, -2);
                            auto params = get(m_document, target).toObject();
                            const auto previous = params.value("obj_name").toString();
                            params[key] = next;
                            const auto id = params.value("obj_name").toString(),
                                       filter = params.value("obj_type").toString("auto");
                            if ((filter == "rp" || !names(m_document, "instance").contains(id)) &&
                                (filter == "instance" || !names(m_document, "ReferencePoint").contains(id)))
                            {
                                params["obj_name"] = "";
                            }
                            if (previous != params.value("obj_name").toString())
                            {
                                params["s"] = 0;
                            }
                            change(target, params, true);
                        }
                        else if (key == "material_model")
                        {
                            const auto target = path.section('/', 0, -2);
                            auto material = get(m_document, target).toObject();
                            auto updated = defaults("material", info["familyType"].toString(), next.toString());
                            for (const auto &id : updated.keys())
                            {
                                if (material.contains(id))
                                {
                                    updated[id] = material[id];
                                }
                            }
                            updated["type"] = info["familyType"];
                            updated["material_model"] = next;
                            change(target, updated, true);
                        }
                        else if (key == "inp_part_name")
                        {
                            const auto target = path.section('/', 0, -2);
                            auto data = get(m_document, target).toObject();
                            if (data[key] == next)
                            {
                                return;
                            }
                            data[key] = next;
                            data["exterior_surface"] = "";
                            change(target, data, true);
                        }
                        else
                        {
                            change(path, next,
                                   key.startsWith("instance_name") || key == "direction" || key == "kind" ||
                                       key == "part_name" || key == "obj_name" || key == "obj_type" ||
                                       key == "mesh_order" || key.endsWith("_id"));
                        }
                    });
            if (combo->isEditable())
            {
                connect(combo->lineEdit(), &QLineEdit::textEdited, this,
                        [this, path](const QString &s) { change(path, s); });
            }
            add(combo);
            return;
        }
        if (type.startsWith("vec") || (value.isArray() && key == "mu"))
        {
            const bool variable = type == "vecN" || key == "mu";
            const bool integer = info["ints"].toBool();
            const bool strings = info["item_type"] == "str";
            auto entries = value.toArray();
            const auto labels = info["components"].toArray();
            int columns = qMin(key == "bounding_box" ? 2 : 3, static_cast<int>(entries.size()));
            auto *box = new QWidget;
            auto *layout = new QVBoxLayout(box);
            layout->setContentsMargins(0, 0, 0, 0);
            auto *grid = new QGridLayout;
            grid->setSpacing(6);
            layout->addLayout(grid);
            for (int i = 0; i < entries.size(); ++i)
            {
                auto *item = new QVBoxLayout;
                auto *row = new QHBoxLayout;
                const auto entry = entries.at(i);
                const auto title = i < labels.size() ? label(labels.at(i)) : caption + " " + QString::number(i);
                auto *heading = new QLabel(title);
                item->addWidget(heading);
                auto *line = new QLineEdit(entry.isDouble() && !integer ? numberText(entry.toDouble())
                                                                        : entry.toVariant().toString());
                line->setMinimumWidth(64);
                line->setAccessibleName(title);
                heading->setBuddy(line);
                row->addWidget(line, 1);
                connect(line, &QLineEdit::textEdited, this,
                        [this, i, path, entries, line, integer, strings](const QString &s)
                        {
                            bool ok = false;
                            double number = integer ? s.toInt(&ok) : s.toDouble(&ok);
                            ok = strings || (ok && std::isfinite(number));
                            line->setStyleSheet(ok ? "" : "border:1px solid #c7656b");
                            if (!ok)
                            {
                                return;
                            }
                            auto array = get(m_document, path).toArray(entries);
                            if (i >= array.size())
                            {
                                return;
                            }
                            array[i] = strings ? QJsonValue(s) : QJsonValue(number);
                            change(path, array);
                        });
                if (variable)
                {
                    row->addWidget(action(
                        "×",
                        [this, path, entries, i]
                        {
                            auto array = get(m_document, path).toArray(entries);
                            array.removeAt(i);
                            change(path, array, true);
                        },
                        true));
                }
                item->addLayout(row);
                grid->addLayout(item, i / columns, i % columns);
                grid->setColumnStretch(i % columns, 1);
            }
            if (variable)
            {
                layout->addWidget(action(t("Add", "添加"),
                                         [this, path, entries, strings]
                                         {
                                             auto array = get(m_document, path).toArray(entries);
                                             array.append(strings ? QJsonValue("") : QJsonValue(0.));
                                             change(path, array, true);
                                         }));
            }
            add(box);
            return;
        }
        if (type == "mat")
        {
            const int size = qMax(1, info["size"].toInt(value.toArray().size()));
            auto *selector = new QToolButton;
            selector->setText(QString("%1×%1").arg(size));
            selector->setProperty("menuButton", true);
            selector->setMinimumWidth(110);
            selector->setFixedHeight(30);
            selector->setPopupMode(QToolButton::InstantPopup);
            auto *menu = new QMenu(selector);
            selector->setMenu(menu);
            auto *popup = new QWidgetAction(menu);
            auto *panel = new QWidget;
            auto *layout = new QVBoxLayout(panel);
            layout->setContentsMargins(8, 8, 8, 8);
            auto *hint = new QLabel(
                t("Inter-surface minimum distance  min_distance[i][j]", "表面间最小距离  min_distance[i][j]"));
            hint->setProperty("textRole", "muted");
            layout->addWidget(hint);
            auto *table = new QTableWidget(size, size);
            table->setObjectName("distanceMatrix");
            QStringList indices;
            for (int i = 0; i < size; ++i)
            {
                indices << QString::number(i);
            }
            table->setHorizontalHeaderLabels(indices);
            table->setVerticalHeaderLabels(indices);
            table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
            table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
            table->verticalHeader()->setDefaultSectionSize(26);
            table->setMaximumHeight(qMin(440, 40 + 30 * size));
            auto load = [=](const QJsonArray &rows)
            {
                const QSignalBlocker block(table);
                for (int r = 0; r < size; ++r)
                {
                    for (int c = 0; c < size; ++c)
                    {
                        const auto entry = rows.at(r)[c];
                        auto *cell = new QTableWidgetItem(entry.isString() ? entry.toString()
                                                                           : QString::number(entry.toDouble(2.5)));
                        table->setItem(r, c, cell);
                    }
                }
            };
            auto save = [=, this]
            {
                QJsonArray matrix;
                for (int r = 0; r < size; ++r)
                {
                    QJsonArray row;
                    for (int c = 0; c < size; ++c)
                    {
                        bool ok = false;
                        auto number = table->item(r, c)->text().toDouble(&ok);
                        if (!ok || !std::isfinite(number))
                        {
                            return;
                        }
                        row.append(number);
                    }
                    matrix.append(row);
                }
                change(path, matrix);
            };
            load(value.toArray());
            connect(table, &QTableWidget::cellChanged, this, save);
            layout->addWidget(table);
            auto *bar = new QHBoxLayout;
            bar->addStretch();
            bar->addWidget(button(t("Reset to default", "全部设为默认"),
                                  [load, save]
                                  {
                                      load({});
                                      save();
                                  }));
            layout->addLayout(bar);
            popup->setDefaultWidget(panel);
            menu->addAction(popup);
            add(selector);
            return;
        }
        if (value.isObject() || value.isArray())
        {
            const auto document = value.isObject() ? QJsonDocument(value.toObject()) : QJsonDocument(value.toArray());
            auto *line = new QLineEdit(QString::fromUtf8(document.toJson(QJsonDocument::Compact)));
            connect(line, &QLineEdit::textEdited, this,
                    [this, path, line](const QString &s)
                    {
                        const auto parsed = QJsonDocument::fromJson(s.toUtf8());
                        line->setStyleSheet(!parsed.isNull() ? "" : "border:1px solid #c7656b");
                        if (parsed.isObject())
                        {
                            change(path, parsed.object());
                        }
                        if (parsed.isArray())
                        {
                            change(path, parsed.array());
                        }
                    });
            add(line);
            return;
        }
        auto *line = new QLineEdit(value.isDouble() ? (type == "float" ? numberText(value.toDouble())
                                                                       : QString::number(value.toDouble(), 'g', 15))
                                                    : value.toString());
        connect(line, &QLineEdit::textEdited, this,
                [=, this](const QString &s)
                {
                    if (!value.isDouble() && type != "float" && type != "int")
                    {
                        change(path, s);
                        return;
                    }
                    bool ok = false;
                    const double number = type == "int" ? s.toInt(&ok) : s.toDouble(&ok);
                    ok = ok && std::isfinite(number) &&
                         (!info.contains("minimum") || number >= info["minimum"].toDouble()) &&
                         (!info.contains("maximum") || number <= info["maximum"].toDouble());
                    line->setStyleSheet(ok ? "" : "border:1px solid #c7656b");
                    if (ok)
                    {
                        change(path, number);
                    }
                });
        add(line);
    }
}
