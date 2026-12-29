#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QWidget>
#include <QHash>
#include <functional>

class QListWidget;
class QSplitter;
class QToolButton;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;
class QTabWidget;
class QScrollArea;
class QPlainTextEdit;
class QFormLayout;
class QMenu;
class QVBoxLayout;

namespace morphopt::gui
{
    class AssetBrowser;
    class Viewport;
    /// Task tree and parameter sheets backed by a single editable .morph document.
    class DefinitionEditor final : public QWidget
    {
        Q_OBJECT
    public:
        explicit DefinitionEditor(QWidget *parent = nullptr);
        static QJsonObject blankDocument(const QString &label = QStringLiteral("untitled"));
        void setDocument(const QJsonObject &document, const QString &baseDirectory);
        void setSourceOrder(const QByteArray &original) { m_sourceOrder = original; }
        const QByteArray &sourceOrder() const { return m_sourceOrder; }
        QJsonObject document() const { return m_document; }
        void replacePart(int index, const QJsonObject &part);
        void setBaseDirectory(const QString &directory, const QJsonObject &savedDocument = {});
        void setLanguage(bool chinese);
        void setDevice(const QString &device);
        void attachPreview(Viewport *view);
        QString device() const { return m_device; }
        QString workers() const { return m_workers; }
        int iterations() const { return m_iterations; }
        QStringList orderedSteps() const { return m_order; }
        bool isModified() const { return m_document != m_saved || m_order != m_savedOrder; }
        void markSaved();
        bool canUndo() const { return m_cursor > 0; }
        bool canRedo() const { return m_history.at(m_cursor).preferred >= 0; }
        int historySize() const { return static_cast<int>(m_history.size()); }
        void setHistoryLimit(int limit);
        void undo();
        void redo();
        QStringList issues() const;
        QString titleFor(const QString &path) const;
        void selectName(const QString &name, const QString &part = {});
        void selectPath(const QString &path);
        void updateIssues();
        const QList<QPair<QString, QString>> &diagnostics() const { return m_diagnostics; }

    signals:
        void documentChanged();
        void convertCadRequested(const QString &name);
        void exportCadRequested(const QString &name);
        void partSetSelected(const QString &partName, const QString &kind, const QString &name);
        void deviceChanged(const QString &device);
        void selectionChanged(const QString &name);
        void issuesChanged();
        void historyChanged();

    private:
        struct Revision
        {
            QJsonObject document;
            QString selection;
            QString label;
            int parent = -1;
            int preferred = -1;
            QList<int> children;
            QStringList order;
        };
        QString t(const char *en, const char *zh) const { return QString::fromUtf8(m_chinese ? zh : en); }
        QString label(const QJsonValue &labels) const { return labels.toArray().at(m_chinese ? 1 : 0).toString(); }
        void commit(const QJsonObject &document, const QString &title, const QString &select, bool redraw = true,
                    QStringList order = {});
        void change(const QString &path, const QJsonValue &value, bool redraw = false);
        void refresh();
        void setInputValid(QLineEdit *line, bool valid);
        void refreshHistory();
        void restore(int row);
        void refreshTab();
        void editPage();
        void menu(QMenu &menu);
        void partPreviewReady(const QString &name, int count);
        void selectReference(const QString &path, const QString &value);
        QJsonObject assignSimpPart(QJsonObject params, const QString &name, const QString &material);
        void addNode(const QString &kind, const QString &type);
        void addCase();
        void renameItem(const QString &path, const QString &family, const QString &oldName, const QString &input = {});
        QLineEdit *nameEditor(const QString &path, const QString &family, const QString &oldName);
        void removeItem();
        void duplicateItem();
        void moveItem(int row);
        QWidget *createAssets();
        QWidget *createSource();
        bool historyCapacity(int limit);
        void deleteCases(const QString &name, const QString &termPath = {});
        void objectFields(QFormLayout *form, const QString &path, const QString &family, const QString &type);
        void field(QFormLayout *form, const QString &path, const QString &caption, const QJsonObject &info = {});
        QString termTitle(const QString &type, bool metric) const;
        void objective(const QString &path);
        void updaterOptions(QMenu *menu, const QString &path);
        void updaterTargets(QMenu *menu);
        void updater(const QString &path, bool material);
        void manager(const QString &mode, const QString &path);
        void properties(QVBoxLayout *layout, const QString &path, const QString &kind);
        void partChildren(QVBoxLayout *layout, const QString &path, const QString &family);
        void addOptions(QMenu *menu, const QString &owner, const QString &family, bool treeMenu = false);
        void addUpdater(const QString &target);
        void orderControls(QVBoxLayout *layout, const QString &path, int index, int count);
        void trackCard(QWidget *card, const QString &path);
        void focusCard(const QString &path);
        bool eventFilter(QObject *watched, QEvent *event) override;
        QWidget *partSetsList(const QString &path);
        int faceCount(const QJsonObject &part) const;
        QString workspaceStatus(const QString &term) const;
        void solver(const QString &path);
        void chooseLoads(QFormLayout *form, const QString &path, bool steps);
        QString initialScript() const;
        void scriptEditor(QVBoxLayout *layout, const QString &path);
        void insertSnippet(const QString &path, QPlainTextEdit *editor, const QJsonObject &snippet);
        void editVariable(const QString &path, const QString &name);
        QWidget *workspace(const QString &path);
        void resample(const QString &path, const QString &field, const QJsonValue &value);
        QPushButton *button(const QString &title, std::function<void()> action);
        QToolButton *action(const QString &caption, const std::function<void()> &slot = {}, bool danger = false);
        QMenu *collection(const QString &caption, QVBoxLayout *layout = nullptr);

        bool m_chinese = true;
        bool m_rendering = false;
        QJsonObject m_document;
        QJsonObject m_saved;
        QString m_base;
        QString m_device;
        QString m_workers;
        int m_iterations = 0;
        QSplitter *m_split;
        Viewport *m_preview = nullptr;
        QString m_path;
        QString m_coalescing;
        // Uncommitted input belongs to the current form, never to the task document.
        QHash<QLineEdit *, QPair<QString, QString>> m_invalidInputs;
        QList<QPair<QString, QString>> m_diagnostics;
        QHash<QString, int> m_faceCounts;
        struct
        {
            QString part, kind, name;
        } m_selectedSet;
        QHash<QString, QString> m_pendingBounds; // Material -> part awaiting a CAD or INP preview.
        QStringList m_order;
        QStringList m_savedOrder;
        QList<Revision> m_history;
        int m_cursor = 0;
        QTreeWidget *m_tree;
        QListWidget *m_timeline;
        QTabWidget *m_tabs;
        QScrollArea *m_scroll;
        QPlainTextEdit *m_source;
        QByteArray m_sourceOrder;
        AssetBrowser *m_assets;
        QLabel *m_historyTitle;
        QToolButton *m_undo;
        QToolButton *m_redo;
        QVBoxLayout *m_form = nullptr;
    };
}
