#include "definition_editor.h"
#include "visualization/initial_design.h"
#include "application/definitions.h"
#include "../visualization/viewport.h"

#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace morphopt::gui
{
    /// File-local previews are independent of the assembly camera and layer selection.
    class AssetBrowser final : public QWidget
    {
    public:
        explicit AssetBrowser(DefinitionEditor *editor)
        {
            auto *layout = new QVBoxLayout(this);
            layout->setContentsMargins(0, 0, 0, 0);
            auto *header = new QHBoxLayout;
            m_hint->setWordWrap(true);
            m_hint->setProperty("textRole", "muted");
            header->addWidget(m_hint, 1);
            header->addWidget(m_reload);
            layout->addLayout(header);
            connect(m_reload, &QPushButton::clicked, editor,
                    [this, editor] { refresh(editor->document(), m_base, m_chinese); });

            m_tree->setColumnCount(3);
            m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
            m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
            m_tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
            connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &AssetBrowser::showSelected);
            m_splitter->addWidget(m_tree);
            auto *details = new QWidget;
            auto *panel = new QVBoxLayout(details);
            panel->setContentsMargins(0, 0, 0, 0);
            m_info->setWordWrap(true);
            m_info->setTextFormat(Qt::PlainText);
            m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
            panel->addWidget(m_info);
            m_message->setWordWrap(true);
            m_message->setTextFormat(Qt::PlainText);
            m_message->setAlignment(Qt::AlignCenter);
            m_stack->addWidget(m_message);
            panel->addWidget(m_stack, 1);
            m_splitter->addWidget(details);
            m_splitter->setStretchFactor(0, 0);
            m_splitter->setStretchFactor(1, 1);
            m_splitter->setChildrenCollapsible(false);
            layout->addWidget(m_splitter, 1);
        }

        void refresh(const QJsonObject &document, const QString &base, bool chinese)
        {
            m_chinese = chinese;
            m_base = base;
            m_hint->setText(t("Files referenced by the current definition. Geometry uses the file's local coordinates.",
                              "当前定义引用的文件资产。几何预览采用文件局部坐标。"));
            m_reload->setText(t("Refresh assets", "刷新资产"));
            m_tree->setHeaderLabels({t("Asset name", "资产名称"), t("Format", "格式"), t("Size", "大小")});
            if (m_view)
            {
                m_view->setLanguage(chinese);
            }
            const QSignalBlocker block(m_tree);
            const auto selected = m_tree->currentItem() ? m_tree->currentItem()->text(0) : QString();
            m_tree->clear();
            try
            {
                m_assets = collectAssets(document, base).assets;
            }
            catch (const std::exception &error)
            {
                m_info->clear();
                message(t("Could not read the asset list: %1", "资产清单读取失败：%1")
                            .arg(QString::fromUtf8(error.what())));
                return;
            }
            QTreeWidgetItem *first = nullptr;
            QTreeWidgetItem *scripts = nullptr;
            QTreeWidgetItem *geometry = nullptr;
            QTreeWidgetItem *fields = nullptr;
            for (qsizetype i = 0; i < m_assets.size(); ++i)
            {
                const auto &asset = m_assets.at(i);
                const bool script = asset.format == "py";
                const bool material = asset.node["kind"] == "material";
                auto *&group = script ? scripts : material ? fields : geometry;
                if (!group)
                {
                    group = new QTreeWidgetItem(m_tree, {script     ? t("Python script (*.py)", "Python 脚本 (*.py)")
                                                         : material ? t("Material fields", "材料场")
                                                                    : t("Geometry assets", "几何资产")});
                    group->setFlags(Qt::ItemIsEnabled);
                    group->setExpanded(true);
                }
                auto *item = new QTreeWidgetItem(
                    group, {asset.name, asset.format.toUpper(),
                            QLocale(QLocale::English, QLocale::UnitedStates).toString(qlonglong(asset.content.size())) +
                                " B"});
                item->setData(0, Qt::UserRole, int(i));
                item->setToolTip(0, asset.relativePath());
                if (!first || asset.name == selected)
                {
                    first = item;
                }
            }
            m_tree->setCurrentItem(first);
            showSelected();
        }

    protected:
        void showEvent(QShowEvent *event) override
        {
            QWidget::showEvent(event);
            if (!m_initialized)
            {
                m_splitter->setSizes({180, qMax(360, height() - 180)});
                m_initialized = true;
            }
        }

    private:
        QString t(const char *en, const char *zh) const { return QString::fromUtf8(m_chinese ? zh : en); }

        void message(const QString &text)
        {
            m_previous = {};
            m_message->setText(text);
            m_stack->setCurrentWidget(m_message);
        }

        void showSelected()
        {
            const auto *item = m_tree->currentItem();
            if (!item || !item->parent())
            {
                m_info->clear();
                message(t("The definition has no file assets. Parametric parts appear in the model viewport.",
                          "当前定义没有文件资产。参数化部件在模型视图中显示。"));
                return;
            }
            const auto &asset = m_assets.at(item->data(0, Qt::UserRole).toInt());
            m_info->setText(t("Export path: %1\nSource: %2\nReferences: %3", "导出路径：%1\n来源：%2\n引用位置：%3")
                                .arg(asset.relativePath(),
                                     asset.source.isEmpty() ? t("Embedded model data", "模型内嵌数据") : asset.source,
                                     asset.references.join(", ")));
            const bool changed = asset.content != m_previous.content || asset.node != m_previous.node ||
                                 asset.source != m_previous.source;
            if (asset.node["kind"] == "material")
            {
                const auto &field = definition::initialDesign(asset.node["params"].toObject(), m_base);
                const auto &b = field.bounds;
                message(field.error.isEmpty() ? t("SIMP control grid · %1", "SIMP 控制网格 · %1").arg(field.fieldSize) +
                                                    QString("\nX [%1, %2]   Y [%3, %4]   Z [%5, %6]")
                                                        .arg(b.at(0).toDouble())
                                                        .arg(b.at(1).toDouble())
                                                        .arg(b.at(2).toDouble())
                                                        .arg(b.at(3).toDouble())
                                                        .arg(b.at(4).toDouble())
                                                        .arg(b.at(5).toDouble())
                                              : field.error);
                return;
            }
            if (asset.format == "py")
            {
                if (!m_script)
                {
                    auto *page = new QWidget;
                    m_script = new QPlainTextEdit;
                    m_script->setReadOnly(true);
                    (new QVBoxLayout(page))->addWidget(m_script);
                    m_stack->addWidget(page);
                }
                if (changed)
                {
                    m_script->setPlainText(QString::fromUtf8(asset.content));
                }
                m_stack->setCurrentWidget(m_script->parentWidget());
            }
            else
            {
                try
                {
                    if (!m_view)
                    {
                        auto *page = new QWidget;
                        auto *layout = new QVBoxLayout(page);
                        layout->setContentsMargins(0, 0, 0, 0);
                        m_counts = new QLabel;
                        layout->addWidget(m_counts);
                        m_view = new Viewport;
                        m_view->setLanguage(m_chinese);
                        layout->addWidget(m_view, 1);
                        m_stack->addWidget(page);
                    }
                    m_stack->setCurrentWidget(m_view->parentWidget());
                    if (changed)
                    {
                        m_size = m_view->showAsset(asset.node, m_base);
                    }
                    m_counts->setText(t("Points: %1 · Cells/facets: %2", "顶点：%1 · 单元/面片：%2")
                                          .arg(m_size.first)
                                          .arg(m_size.second));
                }
                catch (const std::exception &error)
                {
                    message(
                        t("Could not preview the asset: %1", "资产预览失败：%1").arg(QString::fromUtf8(error.what())));
                    return;
                }
            }
            m_previous = asset;
        }

        QLabel *m_hint = new QLabel;
        QPushButton *m_reload = new QPushButton;
        QSplitter *m_splitter = new QSplitter(Qt::Vertical);
        QTreeWidget *m_tree = new QTreeWidget;
        QLabel *m_info = new QLabel;
        QStackedWidget *m_stack = new QStackedWidget;
        QLabel *m_message = new QLabel;
        QLabel *m_counts = nullptr;
        Viewport *m_view = nullptr;
        QPlainTextEdit *m_script = nullptr;
        QList<DefinitionAsset> m_assets;
        DefinitionAsset m_previous;
        std::pair<qsizetype, qsizetype> m_size;
        QString m_base;
        bool m_chinese = true;
        bool m_initialized = false;
    };

    QWidget *DefinitionEditor::createSource()
    {
        m_source = new QPlainTextEdit;
        m_source->setReadOnly(true);
        return m_source;
    }

    QWidget *DefinitionEditor::createAssets()
    {
        m_assets = new AssetBrowser(this);
        return m_assets;
    }

    void DefinitionEditor::refreshTab()
    {
        if (m_tabs->currentIndex() == 1)
        {
            QString source;
            try
            {
                source = QString::fromUtf8(taskSource(m_document, m_sourceOrder, orderedSteps(), m_base));
            }
            catch (const std::exception &error)
            {
                source = QString::fromUtf8(error.what());
            }
            if (source != m_source->toPlainText())
            {
                const int position = m_source->verticalScrollBar()->value();
                m_source->setPlainText(source);
                m_source->verticalScrollBar()->setValue(position);
            }
        }
        if (m_tabs->currentIndex() == 2)
        {
            m_assets->refresh(m_document, m_base, m_chinese);
        }
    }
}
