#include "fonts.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDynamicPropertyChangeEvent>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <QMap>

namespace morphopt::gui
{
    namespace
    {
        const QStringList roles{"body", "tree", "heading", "code", "chart"};

        struct Preference
        {
            QFont western;
            QString chinese;

            QFont composed() const
            {
                auto font = western;
                if (!chinese.isEmpty() && chinese != western.family())
                {
                    font.setFamilies({western.family(), chinese});
                }
                return font;
            }
        };

        /// Preserve the startup font across repeated theme and preference changes.
        class RoleFonts final : public QObject
        {
        public:
            RoleFonts() : QObject(qApp), system(qApp->font())
            {
                read();
                qApp->installEventFilter(this);
            }

            QFont system;
            QMap<QString, Preference> saved;

            void read()
            {
                const QSettings settings;
                for (const auto &role : roles)
                {
                    const auto prefix = "fonts/" + role + "/";
                    const auto value = settings.value(prefix + "western").toString();
                    QFont western;
                    if (value.isEmpty() || !western.fromString(value))
                    {
                        western = system;
                    }
                    saved[role] = {western, settings.value(prefix + "chinese").toString()};
                }
            }

            void apply(QWidget *widget) const
            {
                const auto role = widget->property("textRole").toString();
                if (role == "sectionHeading" || role == "dialogTitle")
                {
                    widget->setFont(saved.value("heading").composed());
                }
                else if (role == "chart")
                {
                    widget->setFont(saved.value("chart").composed());
                }
                else if (widget->objectName() == "modelTree" && qobject_cast<QTreeWidget *>(widget))
                {
                    widget->setFont(saved.value("tree").composed());
                }
                else if (qobject_cast<QPlainTextEdit *>(widget))
                {
                    widget->setFont(saved.value("code").composed());
                }
            }

            bool eventFilter(QObject *object, QEvent *event) override
            {
                if (event->type() == QEvent::Polish ||
                    (event->type() == QEvent::DynamicPropertyChange &&
                     static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "textRole"))
                {
                    if (auto *widget = qobject_cast<QWidget *>(object))
                    {
                        apply(widget);
                    }
                }
                return false;
            }
        };

        RoleFonts &preferences()
        {
            static auto *fonts = new RoleFonts;
            return *fonts;
        }
    }

    QFont roleFont(const QString &role)
    {
        const auto &fonts = preferences();
        return fonts.saved.contains(role) ? fonts.saved.value(role).composed() : fonts.system;
    }

    void applyFonts()
    {
        auto &fonts = preferences();
        fonts.read();
        const auto body = roleFont("body");
        if (qApp->font() != body)
        {
            qApp->setFont(body);
            qApp->setStyleSheet(qApp->styleSheet());
        }
        for (auto *widget : QApplication::allWidgets())
        {
            fonts.apply(widget);
            widget->update();
        }
    }

    void editFonts(QWidget *parent, bool chinese)
    {
        const auto text = [chinese](const char *en, const char *zh) { return QString::fromUtf8(chinese ? zh : en); };
        const QStringList names{text("Interface text", "界面正文"), text("Left model tree", "左侧模型树"),
                                text("Editor headings", "编辑区标题"), text("Code", "代码"), text("Charts", "图表")};
        const QStringList descriptions{
            text("Menus, buttons, forms, descriptions and edit history.", "菜单、按钮、表单、说明文字和操作历史。"),
            text("Nodes in the model tree on the left of the definition workspace.", "优化定义页面左侧的模型树节点。"),
            text("Section headings in the editor and titles in the setup wizard.",
                 "中间编辑区的章节标题和向导对话框标题。"),
            text("Code editors and the read-only source page.", "代码编辑器及“代码（只读）”页面。"),
            text("Objective chart title, axis labels and tick labels.",
                 "优化过程中目标值曲线的标题、坐标名称和刻度。")};
        const QStringList samples{
            text("Preview: Settings 设置 123", "预览：设置和说明 Settings 123"),
            text("Preview: Geometry 几何 [GeometryParams]", "预览：几何 [GeometryParams]"),
            text("Preview: Part definition 部件定义", "预览：部件定义 Part"),
            text("Preview: parameters 参数  def objective():", "预览：定义参数  def objective():"),
            text("Preview: Objective 目标值 1.23", "预览：目标值 Objective 1.23")};
        auto draft = preferences().saved;
        const auto system = preferences().system;
        QDialog dialog(parent);
        dialog.setWindowTitle(text("Fonts", "字体设置"));
        dialog.resize(820, 460);
        auto *outer = new QVBoxLayout(&dialog);
        auto *hint = new QLabel(
            text("Changes update the preview only. Click Apply to save and apply them while keeping this window open. "
                 "Click Confirm to save and close. Cancel or close the window to discard unapplied changes. Each "
                 "category has separate Chinese and Western fonts and a shared size.",
                 "修改只更新预览。点击应用后保存设置并保持窗口打开；点击确认后保存并关闭。取消或关闭窗口会丢弃尚未应用"
                 "的修改。每一项可分别设置中文和西文字体，字号共用。"));
        hint->setProperty("textRole", "muted");
        hint->setWordWrap(true);
        outer->addWidget(hint);
        auto *content = new QHBoxLayout;
        auto *categories = new QListWidget;
        categories->setFixedWidth(180);
        categories->setSpacing(4);
        categories->addItems(names);
        content->addWidget(categories);
        auto *panel = new QWidget;
        auto *layout = new QVBoxLayout(panel);
        auto *title = new QLabel;
        title->setProperty("textRole", "sectionHeading");
        layout->addWidget(title);
        auto *description = new QLabel;
        description->setWordWrap(true);
        description->setProperty("textRole", "muted");
        layout->addWidget(description);

        auto *form = new QFormLayout;
        const auto families = [&](QFontDatabase::WritingSystem script)
        {
            auto *combo = new QComboBox;
            combo->addItem(text("System default", "系统默认"), "");
            for (const auto &family : QFontDatabase::families(script))
            {
                combo->addItem(family, family);
            }
            return combo;
        };
        auto *western = families(QFontDatabase::Any);
        auto *han = families(QFontDatabase::SimplifiedChinese);
        auto *style = new QComboBox;
        auto *size = new QDoubleSpinBox;
        size->setRange(5., 100.);
        size->setDecimals(1);
        size->setSuffix(" pt");
        size->setKeyboardTracking(false);
        form->addRow(text("Western font", "西文字体"), western);
        form->addRow(text("Chinese font", "中文字体"), han);
        form->addRow(text("Western style", "西文字形"), style);
        form->addRow(text("Font size", "字号"), size);
        layout->addSpacing(10);
        layout->addLayout(form);
        layout->addSpacing(10);
        auto *previewLabel = new QLabel(text("Preview", "预览"));
        previewLabel->setProperty("textRole", "muted");
        layout->addWidget(previewLabel);
        auto *preview = new QLabel;
        preview->setWordWrap(true);
        preview->setFrameShape(QFrame::StyledPanel);
        preview->setMargin(16);
        preview->setMinimumHeight(80);
        layout->addWidget(preview);
        layout->addStretch(1);
        auto *row = new QHBoxLayout;
        row->addStretch(1);
        auto *reset = new QPushButton(text("Restore system font", "恢复系统字体"));
        row->addWidget(reset);
        layout->addLayout(row);
        content->addWidget(panel, 1);
        outer->addLayout(content, 1);
        auto *footer = new QHBoxLayout;
        auto *resetAll = new QPushButton(text("Restore all system fonts", "全部恢复系统字体"));
        footer->addWidget(resetAll);
        footer->addStretch(1);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto *apply = buttons->button(QDialogButtonBox::Apply);
        apply->setText(text("Apply", "应用"));
        buttons->button(QDialogButtonBox::Ok)->setText(text("Confirm", "确认"));
        buttons->button(QDialogButtonBox::Cancel)->setText(text("Cancel", "取消"));
        footer->addWidget(buttons);
        outer->addLayout(footer);

        const auto current = [&]() -> Preference & { return draft[roles.at(categories->currentRow())]; };
        const auto refresh = [&]
        {
            const int index = categories->currentRow();
            if (index < 0)
            {
                return;
            }
            title->setText(names.at(index));
            description->setText(descriptions.at(index));
            preview->setText(samples.at(index));
            const auto &choice = current();
            const auto &font = choice.western;
            const auto select = [](QComboBox *combo, const QString &family)
            {
                int index = combo->findData(family);
                if (index < 0)
                {
                    combo->addItem(family, family);
                    index = combo->count() - 1;
                }
                combo->setCurrentIndex(index);
            };
            select(western, font.family() == system.family() ? QString("") : font.family());
            select(han, choice.chinese);
            style->clear();
            style->addItems(QFontDatabase::styles(font.family()));
            int i = style->findText(font.styleName().isEmpty() ? QFontInfo(font).styleName() : font.styleName());
            if (i < 0)
            {
                i = style->findText(QFontDatabase::styleString(font));
            }
            style->setCurrentIndex(std::max(i, 0));
            const QSignalBlocker guard(size);
            size->setValue(font.pointSizeF() > 0 ? font.pointSizeF() : 10.);
            preview->setFont(choice.composed());
        };
        const auto save = [&]
        {
            QSettings settings;
            for (const auto &role : roles)
            {
                const auto prefix = "fonts/" + role + "/";
                const auto &choice = draft[role];
                if (choice.western == system)
                {
                    settings.remove(prefix + "western");
                }
                else
                {
                    settings.setValue(prefix + "western", choice.western.toString());
                }
                if (choice.chinese.isEmpty())
                {
                    settings.remove(prefix + "chinese");
                }
                else
                {
                    settings.setValue(prefix + "chinese", choice.chinese);
                }
            }
            applyFonts();
            refresh();
        };

        QObject::connect(categories, &QListWidget::currentRowChanged, &dialog, refresh);
        QObject::connect(western, &QComboBox::activated, &dialog,
                         [&]
                         {
                             auto &font = current().western;
                             const auto family = western->currentData().toString();
                             if (family.isEmpty())
                             {
                                 const auto pt = font.pointSizeF();
                                 font = system;
                                 if (pt > 0)
                                 {
                                     font.setPointSizeF(pt);
                                 }
                             }
                             else
                             {
                                 font.setFamily(family);
                             }
                             refresh();
                         });
        QObject::connect(han, &QComboBox::activated, &dialog,
                         [&]
                         {
                             current().chinese = han->currentData().toString();
                             refresh();
                         });
        QObject::connect(style, &QComboBox::activated, &dialog,
                         [&]
                         {
                             auto &font = current().western;
                             const auto pt = font.pointSizeF();
                             font = QFontDatabase::font(font.family(), style->currentText(),
                                                        std::max(1, font.pointSize()));
                             if (pt > 0)
                             {
                                 font.setPointSizeF(pt);
                             }
                             refresh();
                         });
        QObject::connect(size, &QDoubleSpinBox::valueChanged, &dialog,
                         [&](double pt)
                         {
                             current().western.setPointSizeF(pt);
                             refresh();
                         });
        QObject::connect(reset, &QPushButton::clicked, &dialog,
                         [&]
                         {
                             current() = {system, {}};
                             refresh();
                         });
        QObject::connect(resetAll, &QPushButton::clicked, &dialog,
                         [&]
                         {
                             for (auto &role : draft)
                             {
                                 role = {system, {}};
                             }
                             refresh();
                         });
        QObject::connect(apply, &QPushButton::clicked, &dialog, save);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog,
                         [&]
                         {
                             save();
                             dialog.accept();
                         });
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        categories->setCurrentRow(0);
        dialog.exec();
    }
}
