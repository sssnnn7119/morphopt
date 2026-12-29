#include "settings.h"
#include "viewport.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <array>

namespace morphopt::gui
{
    namespace
    {
        struct Option
        {
            const char *key;
            double RenderSettings::*value;
            double maximum;
            double step;
            const char *label;
            const char *labelZh;
            const char *hint;
            const char *hintZh;
        };

        constexpr Option options[] = {
            {"light_intensity", &RenderSettings::intensity, 3., .1, "Light intensity", "光照强度",
             "Scale the key and fill lights together. Zero disables direct illumination.",
             "整体缩放主光与辅助光的强度，0 为关闭直接光照。"},
            {"ambient", &RenderSettings::ambient, 1., .05, "Ambient", "环境光",
             "Base brightness independent of surface direction.", "不随表面方向变化的基础亮度。"},
            {"diffuse", &RenderSettings::diffuse, 1., .05, "Diffuse", "漫反射",
             "Brightness determined by the angle between the surface and light.", "随表面与光源夹角变化的亮度。"},
            {"specular", &RenderSettings::specular, 1., .05, "Specular", "高光强度",
             "Intensity of specular reflections.", "镜面反射的亮度。"},
            {"specular_power", &RenderSettings::power, 128., 1., "Specular power", "高光集中度",
             "Higher values concentrate the highlight.", "数值越大，高光区域越集中。"}};
    }

    RenderSettings RenderSettings::read()
    {
        QSettings stored;
        const auto data = QJsonDocument::fromJson(stored.value("visualization").toString().toUtf8()).object();
        RenderSettings values;
        values.lightTheme = stored.value("theme", "dark") == "light";
        values.parallel = data["parallel_projection"].toBool(true);
        values.smooth = data["smooth_shading"].toBool(true);
        for (const auto &option : options)
        {
            const auto value = data[option.key].toDouble(values.*option.value);
            if (value >= (option.value == &RenderSettings::power ? 1. : 0.) && value <= option.maximum)
            {
                values.*option.value = value;
            }
        }
        return values;
    }

    void RenderSettings::save() const
    {
        QJsonObject data{{"parallel_projection", parallel}, {"smooth_shading", smooth}};
        for (const auto &option : options)
        {
            data.insert(option.key, this->*option.value);
        }
        QSettings().setValue("visualization", QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
    }

    void Viewport::editSettings(QWidget *parent, bool chinese)
    {
        QDialog dialog(parent);
        dialog.setWindowTitle(chinese ? "可视化设置" : "Visualization");
        dialog.resize(880, 500);
        auto *layout = new QVBoxLayout(&dialog);
        auto *hint =
            new QLabel(chinese ? "设置应用于所有三维视口，并保存在本机。修改先在右侧预览；点击“应用”或“确认”后生效。"
                               : "Preferences apply to all 3D viewports and are saved locally. Preview changes here, "
                                 "then choose Apply or OK.");
        hint->setWordWrap(true);
        layout->addWidget(hint);
        auto *content = new QHBoxLayout;
        layout->addLayout(content, 1);
        auto *controls = new QWidget;
        controls->setMinimumWidth(250);
        auto *column = new QVBoxLayout(controls);
        column->setContentsMargins(0, 0, 12, 0);
        auto *form = new QFormLayout;
        column->addLayout(form);
        column->addStretch();
        content->addWidget(controls);
        auto *projection = new QComboBox;
        projection->setObjectName("projection");
        projection->addItem(chinese ? "平行投影" : "Parallel", true);
        projection->addItem(chinese ? "透视投影" : "Perspective", false);
        form->addRow(chinese ? "投影方式" : "Projection", projection);
        auto *preview = new Viewport;
        preview->setLanguage(chinese);
        preview->setMinimumSize(350, 300);
        content->addWidget(preview, 1);
        auto draft = RenderSettings::read();
        std::array<QDoubleSpinBox *, std::size(options)> fields;
        for (std::size_t i = 0; i < fields.size(); ++i)
        {
            const auto &option = options[i];
            auto *field = fields[i] = new QDoubleSpinBox;
            field->setObjectName(option.key);
            const bool power = option.value == &RenderSettings::power;
            field->setRange(power ? 1. : 0., option.maximum);
            field->setDecimals(power ? 0 : 2);
            field->setSingleStep(option.step);
            field->setKeyboardTracking(false);
            field->setToolTip(chinese ? option.hintZh : option.hint);
            form->addRow(chinese ? option.labelZh : option.label, field);
            connect(field, &QDoubleSpinBox::valueChanged, &dialog,
                    [&, member = option.value](double value)
                    {
                        draft.*member = value;
                        preview->configure(draft);
                    });
        }
        auto *smooth = new QCheckBox(chinese ? "平滑表面着色" : "Smooth surface shading");
        form->addRow(smooth);
        connect(smooth, &QCheckBox::toggled, &dialog,
                [&](bool checked)
                {
                    draft.smooth = checked;
                    preview->configure(draft);
                });
        connect(projection, &QComboBox::currentIndexChanged, &dialog,
                [&]
                {
                    draft.parallel = projection->currentData().toBool();
                    preview->configure(draft);
                });
        const auto load = [&]
        {
            const QSignalBlocker a(projection), b(smooth);
            projection->setCurrentIndex(projection->findData(draft.parallel));
            smooth->setChecked(draft.smooth);
            for (std::size_t i = 0; i < fields.size(); ++i)
            {
                const QSignalBlocker block(fields[i]);
                fields[i]->setValue(draft.*options[i].value);
            }
            preview->configure(draft);
        };
        auto *footer = new QHBoxLayout;
        layout->addLayout(footer);
        auto *reset = new QPushButton(chinese ? "恢复默认设置" : "Restore defaults");
        footer->addWidget(reset);
        footer->addStretch();
        connect(reset, &QPushButton::clicked, &dialog,
                [&]
                {
                    const bool light = draft.lightTheme;
                    draft = {};
                    draft.lightTheme = light;
                    load();
                });
        using Buttons = QDialogButtonBox;
        auto *buttons = new Buttons(Buttons::Apply | Buttons::Ok | Buttons::Cancel);
        buttons->button(Buttons::Apply)->setText(chinese ? "应用" : "Apply");
        buttons->button(Buttons::Ok)->setText(chinese ? "确认" : "Confirm");
        buttons->button(Buttons::Cancel)->setText(chinese ? "取消" : "Cancel");
        footer->addWidget(buttons);
        const auto apply = [&]
        {
            draft.save();
            refreshSettings();
        };
        connect(buttons->button(Buttons::Apply), &QPushButton::clicked, &dialog, apply);
        connect(buttons, &Buttons::accepted, &dialog,
                [&]
                {
                    apply();
                    dialog.accept();
                });
        connect(buttons, &Buttons::rejected, &dialog, &QDialog::reject);
        preview->previewSettings();
        load();
        dialog.exec();
    }
}
