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
#include <QStyle>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cmath>

namespace morphopt::gui
{
    using namespace definition;

    namespace
    {
        // Keep shared parameters when either the material law or the field source changes.
        QJsonObject materialSettings(const QJsonObject &current, const QString &model, bool fromFile)
        {
            const auto type = current["type"].toString();
            auto params = defaults("material", type, model, fromFile);
            for (const auto &key : params.keys())
            {
                if (current.contains(key))
                {
                    params[key] = current[key];
                }
            }
            if (params.value("mu").isArray() && model != "Ogden")
            {
                params["mu"] = params.value("mu").toArray().at(0).toDouble(.482);
            }
            params["type"] = type;
            params["material_model"] = model;
            return params;
        }

        // The task format accepts a scalar for a single Ogden term.
        QJsonArray sequence(const QJsonValue &value)
        {
            return value.isDouble() ? QJsonArray{value} : value.toArray();
        }
    }

    void DefinitionEditor::setInputValid(QLineEdit *line, bool valid)
    {
        const bool invalid = !valid;
        if (m_invalidInputs.contains(line) == invalid)
        {
            return;
        }
        if (valid)
        {
            m_invalidInputs.remove(line);
        }
        else
        {
            const auto message = t("%1: invalid input. The previous value is still stored.",
                                   "%1 输入无效，仍保留上次有效值。").arg(line->accessibleName());
            m_invalidInputs.insert(line, {m_path, message});
        }
        line->setProperty("invalid", invalid);
        line->style()->unpolish(line);
        line->style()->polish(line);
        line->update();
        updateIssues();
        emit issuesChanged();
    }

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
        const auto caption = m_tree->currentItem() ? m_tree->currentItem()->text(0) : t("Model definition", "模型定义");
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
            auto *hint = new QLabel(m_path.isEmpty()
                                        ? t("Select an item in the model tree to edit its settings.",
                                            "在左侧模型树中选择要编辑的项目。")
                                        : t("Select geometry, loads and boundary conditions, or materials in the model tree.",
                                            "在左侧模型树中选择几何、载荷与边界条件或材料。"));
            hint->setProperty("textRole", "muted");
            hint->setWordWrap(true);
            m_form->addWidget(hint);
        }
        if (!managed && kind != "solver" && mode != "updater")
        {
            m_form->addStretch();
        }
        if (!m_selectedSet.kind.isEmpty())
        {
            auto *sets = page->findChild<QTreeWidget *>("partSets");
            if (!sets || !sets->currentItem())
            {
                const auto previous = m_selectedSet.part;
                m_selectedSet = {};
                emit partSetSelected(previous, {}, {});
            }
        }
        m_scroll->setWidget(page);
        m_scroll->verticalScrollBar()->setValue(pos);
        if (!m_invalidInputs.isEmpty())
        {
            m_invalidInputs.clear();
            updateIssues();
            emit issuesChanged();
        }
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
        const auto selected = defaults(family, type, object["material_model"].toString(), object.contains("file"));
        auto extra = object.keys();
        for (const auto &key : {"type", "operation_type", "operation_id", "data"})
        {
            extra.removeAll(key);
        }
        for (const QJsonValue f : descriptions)
        {
            auto key = f["key"].toString();
            extra.removeAll(key);
            if (type == "SIMP_BSPFieldMaterials" && key == "file")
            {
                auto *source = new QComboBox;
                source->setObjectName("initial_field");
                source->addItems({t("Uniform", "均匀初值"), t("From file", "从文件读取")});
                source->setCurrentIndex(object.contains("file"));
                form->addRow(t("Initial field", "初始场"), source);
                connect(source, &QComboBox::currentIndexChanged, this,
                        [this, path](int index)
                        {
                            const auto current = get(m_document, path).toObject();
                            auto params = materialSettings(current, current["material_model"].toString(), index == 1);
                            if (index == 0)
                            {
                                const auto id = get(m_document, path.section('/', 0, -2))["name"].toString();
                                params = assignSimpPart(params, params["part_name"].toString(), id);
                            }
                            change(path, params, true);
                        });
            }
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
            if (type == "VolFrac" && key == "elementname")
            {
                const auto block = object[key].toString();
                form->addRow(t("Element block", "单元集"),
                             new QLabel(block.isEmpty()
                                            ? t("Select a block in the SIMP material", "请先在 SIMP 材料中选择单元集")
                                            : block));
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
            if (object["material_model"] == "Ogden" && (key == "mu" || key == "alpha"))
            {
                info["type"] = "vecN";
                info["help"] = QJsonArray{"Each Ogden term pairs a modulus μ with an exponent α.",
                                          "每个 Ogden 项由一个剪切模量 μ 和一个指数 α 配对组成。"};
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
        const auto help = label(info["help"]);
        const auto parameter = info["key"].toString(key);
        text->setToolTip(t("Parameter: ", "参数名：") + parameter + (help.isEmpty() ? QString() : "\n" + help));
        text->setTextFormat(Qt::PlainText);

        auto add = [&](QWidget *control)
        {
            control->setObjectName(key);
            control->setToolTip(text->toolTip());
            control->setAccessibleName(caption);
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
            auto *group = new QWidget;
            auto *bar = new QHBoxLayout(group);
            bar->setContentsMargins(0, 0, 0, 0);
            const QStringList axes{"X", "Y", "Z", "Rx", "Ry", "Rz"};
            const auto size = info["size"].toInt(6);
            for (int i = 0; i < size; ++i)
            {
                auto *box = new QCheckBox(axes.at(i));
                box->setAccessibleName(caption + " · " + axes.at(i));
                if (!i)
                {
                    group->setFocusProxy(box);
                }
                box->setChecked(value.toArray().contains(i));
                bar->addWidget(box);
                connect(box, &QCheckBox::toggled, this,
                        [this, path, value, i, size](bool on)
                        {
                            auto current = get(m_document, path);
                            auto selected = (current.isUndefined() ? value : current).toArray();
                            QJsonArray result;
                            for (int j = 0; j < size; ++j)
                            {
                                if (j == i ? on : selected.contains(j))
                                {
                                    result.append(j);
                                }
                            }
                            change(path, result);
                        });
            }
            bar->addStretch();
            add(group);
            return;
        }
        if (type == "file" || type == "folder")
        {
            auto *bar = new QHBoxLayout;
            auto *line = new QLineEdit(value.toString());
            line->setObjectName(key);
            line->setAccessibleName(caption);
            line->setToolTip(text->toolTip());
            text->setBuddy(line);
            auto update = [this, path, key](const QString &next)
            {
                if (get(m_document, path) == next)
                {
                    return;
                }
                if (key != "mesh_file")
                {
                    change(path, next);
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
            if (key == "mesh_file" || info.contains("filter"))
            {
                connect(line, &QLineEdit::editingFinished, this, [line, update] { update(line->text()); });
            }
            else
            {
                connect(line, &QLineEdit::textEdited, this, update);
            }
            bar->addWidget(line, 1);
            const QString filter = info.contains("filter")        ? info["filter"].toString()
                                   : key == "path_stl"            ? "STL (*.stl *.STL)"
                                   : key == "mesh_file"           ? "Abaqus (*.inp *.INP)"
                                   : path.contains("/variables/") ? "Python (*.py)"
                                                                  : "STEP (*.step *.stp *.STEP *.STP)";
            auto *browse = button("…",
                                  [=, this]
                                  {
                                      const auto start =
                                          line->text().isEmpty() ? m_base : QDir(m_base).absoluteFilePath(line->text());
                                      const auto file = type == "folder"
                                                            ? FileDialog::getExistingDirectory(this, caption, start)
                                                            : FileDialog::getOpenFileName(this, caption, start, filter);
                                      if (!file.isEmpty())
                                      {
                                          const auto relative = QDir(m_base).relativeFilePath(file);
                                          line->setText(relative);
                                          update(relative);
                                      }
                                  });
            browse->setToolTip(t("Browse…", "浏览…"));
            browse->setAccessibleName(t("Browse for ", "浏览") + caption);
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
        const auto instanceKey = instanceField(key);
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
            namesList = displacementComponents;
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
        else if (!instanceKey.isEmpty() || key == "elementname" || (key == "exterior_surface" && type == "combo"))
        {
            const auto instance = current[instanceKey].toString();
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
                const auto updates = get(m_document, section(m_document, "updater") + "/params/geometry").toArray();
                namesList = partSets(selectedPart, m_base, faceCount(selectedPart), updates).forField(key);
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
            const bool setChoice = !instanceKey.isEmpty() && typeName(selectedPart) != "INPPart";
            const bool reference = key.startsWith("rp_name") || key.startsWith("instance_name") || key == "obj_name" ||
                                   key == "input_id" || key == "object_id" || key == "tool_id";
            combo->setEditable(!reference && !setChoice && !objectiveChoice && type == "combo" &&
                               info["editable"].toBool(true));
            combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            combo->setMinimumContentsLength(12);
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
                else if (name.isEmpty() && (setChoice || key.startsWith("instance_name") || key.startsWith("rp_name") ||
                                            key.endsWith("_id") || key == "part_name" || key == "inp_part_name" ||
                                            key == "exterior_surface"))
                {
                    name = t("Select %1", "请选择%1").arg(caption);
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
                    name = current["type"] == "SIMP_BSPFieldMaterials" ? t("Select an element block", "选择单元集")
                                                                       : t("Select all", "全选");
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
                if (!combo->isEditable())
                {
                    const auto raw = value.toVariant().toString();
                    combo->setPlaceholderText(raw.isEmpty() ? t("Select %1", "请选择%1").arg(caption)
                                                            : t("Invalid selection · %1", "无效选择 · %1").arg(raw));
                }
                else
                {
                    combo->setEditText(value.toVariant().toString());
                }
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
                        else if (key.startsWith("instance_name"))
                        {
                            const auto target = path.section('/', 0, -2);
                            auto params = get(m_document, target).toObject();
                            params[key] = next;
                            for (const QString &field : params.keys())
                            {
                                if (instanceField(field) == key)
                                {
                                    params[field] = "";
                                }
                            }
                            change(target, params, true);
                        }
                        else if (key == "part_name" && current["type"] == "SIMP_BSPFieldMaterials")
                        {
                            const auto target = path.section('/', 0, -2);
                            const auto id = get(m_document, target.section('/', 0, -2))["name"].toString();
                            change(target, assignSimpPart(get(m_document, target).toObject(), next.toString(), id),
                                   true);
                        }
                        else if (key == "part_name" && current["type"] == "HomogeneousMaterial")
                        {
                            const auto target = path.section('/', 0, -2);
                            auto material = get(m_document, target).toObject();
                            material[key] = next;
                            material["elementname"] = "";
                            change(target, material, true);
                        }
                        else if (key == "material_model")
                        {
                            const auto target = path.section('/', 0, -2);
                            const auto material = get(m_document, target).toObject();
                            change(target, materialSettings(material, next.toString(), material.contains("file")), true);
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
                                   key == "direction" || key == "kind" || key == "part_name" || key == "mesh_order" ||
                                       key.endsWith("_id"));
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
            auto entries = sequence(value);
            const auto length = type.mid(3).toInt();
            if (length > 0)
            {
                // Display all axes of a malformed import and repair the vector on its first edit.
                const auto initial = info["default"].toArray();
                while (entries.size() < length)
                {
                    entries.append(initial.at(entries.size()).toDouble());
                }
                while (entries.size() > length)
                {
                    entries.removeLast();
                }
            }
            const auto labels = info["components"].toArray();
            const int columns = qBound(1, static_cast<int>(entries.size()), key == "bounding_box" ? 2 : 3);
            auto *box = new QWidget;
            box->setProperty("sequencePath", path);
            auto *layout = new QVBoxLayout(box);
            layout->setContentsMargins(0, 0, 0, 0);
            auto *grid = new QGridLayout;
            grid->setSpacing(6);
            layout->addLayout(grid);
            const auto resize = [this, path, key, strings, entries](int index)
            {
                const auto target = path.section('/', 0, -2);
                auto params = get(m_document, target).toObject();
                auto array = sequence(params.value(key));
                if (!params.contains(key))
                {
                    array = entries;
                }
                const bool adding = index < 0;
                if (params.value("material_model") == "Ogden")
                {
                    const auto other = key == "mu" ? QStringLiteral("alpha") : QStringLiteral("mu");
                    auto paired = sequence(params.value(other));
                    // Keep complete pairs together, but allow unequal imported lists to be repaired.
                    if (array.size() == paired.size())
                    {
                        if (adding)
                        {
                            paired.append(other == "alpha" ? 2. : 0.);
                        }
                        else
                        {
                            paired.removeAt(index);
                        }
                        params[other] = paired;
                    }
                }
                if (adding)
                {
                    array.append(strings ? QJsonValue("") : QJsonValue(key == "alpha" ? 2. : 0.));
                }
                else
                {
                    array.removeAt(index);
                }
                params[key] = array;
                change(target, params, true);
                if (adding)
                {
                    for (auto *group : m_scroll->widget()->findChildren<QWidget *>(key))
                    {
                        if (group->property("sequencePath").toString() == path)
                        {
                            const auto edits = group->findChildren<QLineEdit *>();
                            if (!edits.isEmpty())
                            {
                                auto *last = edits.last();
                                QTimer::singleShot(0, last,
                                                   [last]
                                                   {
                                                       last->setFocus();
                                                       last->selectAll();
                                                   });
                            }
                            break;
                        }
                    }
                }
            };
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
                if (!i)
                {
                    box->setFocusProxy(line);
                }
                heading->setBuddy(line);
                row->addWidget(line, 1);
                connect(line, &QLineEdit::textEdited, this,
                        [this, i, path, entries, line, integer, strings](const QString &s)
                        {
                            bool ok = false;
                            double number = integer ? s.toInt(&ok) : s.toDouble(&ok);
                            ok = strings || (ok && std::isfinite(number));
                            setInputValid(line, ok);
                            if (!ok)
                            {
                                return;
                            }
                            auto array = get(m_document, path).toArray(entries);
                            if (array.size() != entries.size())
                            {
                                array = entries;
                            }
                            array[i] = strings ? QJsonValue(s) : QJsonValue(number);
                            change(path, array);
                        });
                if (variable)
                {
                    auto *remove = action("×", [resize, i] { resize(i); }, true);
                    remove->setToolTip(t("Delete ", "删除") + title);
                    remove->setAccessibleName(remove->toolTip());
                    remove->setEnabled(current["material_model"] != "Ogden" || entries.size() > 1);
                    row->addWidget(remove);
                }
                item->addLayout(row);
                grid->addLayout(item, i / columns, i % columns);
                grid->setColumnStretch(i % columns, 1);
            }
            if (variable)
            {
                auto *append = action(t("Add", "添加"), [resize] { resize(-1); });
                append->setAccessibleName(t("Add ", "添加") + caption);
                layout->addWidget(append);
            }
            if (key == "bounding_box" && current["type"] == "SIMP_BSPFieldMaterials")
            {
                layout->addWidget(
                    button(t("Fit to part", "按部件范围填充"),
                           [this, path]
                           {
                               const auto target = path.section('/', 0, -2);
                               const auto data = get(m_document, target).toObject();
                               const auto id = get(m_document, target.section('/', 0, -2))["name"].toString();
                               change(target, assignSimpPart(data, data["part_name"].toString(), id), true);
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
            const auto description =
                t("Inter-surface minimum distance  min_distance[i][j]", "表面间最小距离  min_distance[i][j]");
            auto *hint = new QLabel(description);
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
            const auto display = [](const QJsonValue &entry)
            { return entry.isString() ? entry.toString() : numberText(entry.toDouble(2.5)); };
            const auto load = [=](const QJsonArray &rows)
            {
                const QSignalBlocker block(table);
                hint->setText(description);
                for (int r = 0; r < size; ++r)
                {
                    for (int c = 0; c < size; ++c)
                    {
                        table->setItem(r, c, new QTableWidgetItem(display(rows.at(r)[c])));
                    }
                }
            };
            load(value.toArray());
            connect(table, &QTableWidget::cellChanged, this,
                    [=, this](int r, int c)
                    {
                        auto *cell = table->item(r, c);
                        bool ok = false;
                        const auto number = cell->text().toDouble(&ok);
                        auto matrix = distanceMatrix(get(m_document, path).toArray(), size).toArray();
                        auto row = matrix.at(r).toArray();
                        if (!ok || !std::isfinite(number))
                        {
                            const QSignalBlocker block(table);
                            cell->setText(display(row.at(c)));
                            hint->setText(t("Enter a finite number. Previous value restored.",
                                            "请输入有限数值。已恢复上次的值。"));
                            return;
                        }
                        hint->setText(description);
                        row[c] = number;
                        matrix[r] = row;
                        change(path, matrix);
                    });
            layout->addWidget(table);
            auto *bar = new QHBoxLayout;
            bar->addStretch();
            bar->addWidget(button(t("Reset to default", "全部设为默认"),
                                  [this, path, size, load]
                                  {
                                      const auto matrix = distanceMatrix(QJsonArray{}, size).toArray();
                                      load(matrix);
                                      change(path, matrix);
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
                        setInputValid(line, !parsed.isNull());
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
                    if (type == "float" && info["default"].isNull() && s.trimmed().isEmpty())
                    {
                        setInputValid(line, true);
                        change(path, QJsonValue::Null);
                        return;
                    }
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
                    setInputValid(line, ok);
                    if (ok)
                    {
                        change(path, number);
                    }
                });
        add(line);
    }
}
