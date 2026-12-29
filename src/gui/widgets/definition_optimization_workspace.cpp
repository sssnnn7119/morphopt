#include "model/validation.h"
#include "definition_editor.h"
#include "application/editor_bindings.h"
#include "application/definitions.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

namespace morphopt::gui
{
    using namespace definition;

    QString DefinitionEditor::workspaceStatus(const QString &path) const
    {
        const auto term = get(m_document, path);
        const auto issue = workspaceIssue(m_document, term, m_chinese);
        if (!issue.isEmpty())
        {
            return issue;
        }
        return t("Automatically registered %1 boundary Gauss-point cases. Inspect the load amplitudes in Load cases.",
                 "已自动注册 %1 个边界高斯点工况，可在“载荷工况”中查看各点的载荷幅值。")
            .arg(term["case_names"].toArray().size());
    }

    void DefinitionEditor::resample(const QString &path, const QString &field, const QJsonValue &value)
    {
        const auto key = path + "/" + field;
        if (value == get(m_document, key))
        {
            return;
        }
        auto task = fromQt(m_document);
        model::edit_workspace(task, model::Path(path.toStdString()), field.toStdString(),
                              fromQt(QJsonArray{value}).at(0));
        // Capture new sample order before QJsonObject sorts the keys.
        auto order = m_order;
        syncStepOrder(order, strings(model::names(task, "step")));
        commit(toQt(task), key, m_path, true, order);
    }

    QWidget *DefinitionEditor::workspace(const QString &path)
    {
        const auto data = get(m_document, path);
        auto *host = new QWidget;
        auto *layout = new QVBoxLayout(host);
        auto *form = new QFormLayout;
        layout->addLayout(form);
        auto *mode = new QComboBox;
        mode->setObjectName("kind");
        mode->addItem(t("Planar position workspace · 2 DoF", "平面位置工作空间 · 2 自由度"), "workspace_plane");
        mode->addItem(t("Spatial position workspace · 3 DoF", "空间位置工作空间 · 3 自由度"), "workspace_space");
        mode->addItem(t("Rotational workspace · 3 DoF", "旋转工作空间 · 3 自由度"), "workspace_rotation");
        mode->addItem(t("Planar pose workspace · 3 DoF", "平面位姿工作空间 · 3 自由度"), "workspace_pose");
        mode->setCurrentIndex(qMax(0, mode->findData(data["kind"].toString())));
        connect(mode, &QComboBox::currentIndexChanged, this,
                [this, mode, path] { resample(path, "kind", mode->currentData().toString()); });
        form->addRow(t("Workspace type", "工作空间类型"), mode);
        auto *reference = new QComboBox;
        reference->setObjectName("reference_point_name");
        reference->addItem(t("Select reference point", "选择参考点"), "");
        for (const auto &name : names(m_document, "ReferencePoint"))
        {
            reference->addItem(name, name);
        }
        reference->setCurrentIndex(qMax(0, reference->findData(data["reference_point_name"].toString())));
        connect(reference, &QComboBox::currentIndexChanged, this, [this, reference, path]
                { resample(path, "reference_point_name", reference->currentData().toString()); });
        form->addRow(t("Reference point", "参考点"), reference);
        auto *gauss = new QSpinBox;
        gauss->setObjectName("gauss_order");
        gauss->setRange(1, 8);
        gauss->setValue(data["gauss_order"].toInt(2));
        gauss->setKeyboardTracking(false);
        connect(gauss, &QSpinBox::valueChanged, this, [this, path](int n) { resample(path, "gauss_order", n); });
        form->addRow(t("Boundary Gauss points per direction", "边界每方向高斯点数"), gauss);
        auto *status = new QLabel(workspaceStatus(path));
        status->setObjectName("workspaceStatus");
        status->setWordWrap(true);
        auto *normalization = new QDoubleSpinBox;
        normalization->setObjectName("normalization");
        normalization->setDecimals(8);
        normalization->setRange(1.e-8, 1.e12);
        normalization->setValue(data["normalization"].toDouble(1.));
        normalization->setKeyboardTracking(false);
        connect(normalization, &QDoubleSpinBox::valueChanged, this,
                [this, path, status](double value)
                {
                    change(path + "/normalization", value);
                    status->setText(workspaceStatus(path));
                });
        form->addRow(t("Workspace normalization scale", "工作空间归一化尺度"), normalization);
        auto *hint = new QLabel(t("Select the load parameters and set their upper limits. A 2D workspace requires two "
                                  "independent inputs and a 3D workspace requires three. Lower limits are zero, upper "
                                  "limits use model units. Parameters in one group vary together.",
                                  "勾选参与工作空间计算的载荷参数，并设置上限。二维工作空间须勾选两个独立输入，三维工作"
                                  "空间须勾选三个。下限为零，上限采用模型单位；同一输入组内的参数同步变化。"));
        hint->setWordWrap(true);
        layout->addWidget(hint);
        auto items = data["inputs"].toArray();
        const auto selected = items.size();
        QJsonArray occupied;
        for (const QJsonValue input : items)
        {
            for (const auto &parameter : input["parameters"].toArray())
            {
                occupied.append(parameter);
            }
        }
        const auto channels = amplitudes(m_document);
        for (const auto &id : names(m_document, "fea_component"))
        {
            for (int i = 0; i < channels[id].toArray().size(); ++i)
            {
                const QJsonArray parameter{id, i};
                if (!occupied.contains(parameter))
                {
                    items.append(QJsonObject{{"parameters", QJsonArray{parameter}}, {"upper", 1.}});
                }
            }
        }
        struct Row
        {
            QCheckBox *check;
            QLineEdit *upper;
            QJsonArray parameters;
        };
        QList<Row> rows;
        for (int i = 0; i < items.size(); ++i)
        {
            const auto parameters = items.at(i)["parameters"].toArray();
            QStringList names;
            for (const QJsonValue item : parameters)
            {
                const auto id = item[0].toString();
                const auto index = item[1].toInt();
                const auto caption = label(channels[id][index]);
                names << (caption.isEmpty() ? id + "[" + QString::number(index) + "]" : id + " · " + caption);
            }
            auto *row = new QHBoxLayout;
            auto *check = new QCheckBox(names.join(" + "));
            check->setChecked(i < selected);
            auto *upper = new QLineEdit(numberText(items.at(i)["upper"].toDouble()));
            upper->setObjectName("upper");
            upper->setAccessibleName(check->text() + " · " + t("Upper limit", "上限"));
            row->addWidget(check, 1);
            row->addWidget(new QLabel(t("Upper limit", "上限")));
            row->addWidget(upper);
            layout->addLayout(row);
            rows.append({check, upper, parameters});
        }
        layout->addWidget(status);
        const auto validate = [this, path, status, rows]
        {
            QString error;
            for (const auto &row : rows)
            {
                const auto issue = row.check->isChecked()
                                       ? model::workspace_limit_issue(row.upper->text().toDouble(), m_chinese)
                                       : std::string{};
                setInputValid(row.upper, issue.empty());
                if (!issue.empty())
                {
                    error = QString::fromStdString(issue);
                }
            }
            status->setText(error.isEmpty() ? workspaceStatus(path) : error);
            return error.isEmpty();
        };
        auto save = [this, path, rows, validate]
        {
            if (!validate())
            {
                return;
            }
            QJsonArray inputs;
            for (const auto &row : rows)
            {
                if (row.check->isChecked())
                {
                    inputs.append(QJsonObject{{"parameters", row.parameters}, {"upper", row.upper->text().toDouble()}});
                }
            }
            resample(path, "inputs", inputs);
        };
        for (const auto &row : rows)
        {
            connect(row.check, &QCheckBox::toggled, this, save);
            connect(row.upper, &QLineEdit::textEdited, this, validate);
            connect(row.upper, &QLineEdit::editingFinished, this, save);
        }
        return host;
    }
}
