#pragma once
#include <QMainWindow>
#include <QSet>
#include <QTemporaryDir>
#include <optional>

class QStackedWidget;
class QTabBar;
class QPushButton;
class QProcess;
class QPlainTextEdit;
class QLabel;
class QToolButton;
class QHBoxLayout;
class QTimer;

namespace morphopt::gui
{
    class DefinitionEditor;
    class ResultsPage;
    class Viewport;
    class AnalysisPage;
    struct TaskFile;

    /// Own the editable document, active child process and independent result workspaces.
    class MainWindow final : public QMainWindow
    {
    public:
        explicit MainWindow(QWidget *parent = nullptr);
        void loadDefinition(const QString &path, bool archived = false);
        bool openResult(const QString &path, bool loadTask = true);
        QString description() const;

    protected:
        bool eventFilter(QObject *object, QEvent *event) override;
        void closeEvent(QCloseEvent *event) override;
        void dropEvent(QDropEvent *event) override;
        void dragEnterEvent(QDragEnterEvent *event) override;

    private:
        DefinitionEditor *m_editor;
        Viewport *m_preview;
        ResultsPage *m_results;
        AnalysisPage *m_analysis;
        QStackedWidget *m_stack;
        QTabBar *m_tabs;
        QPushButton *m_run;
        QToolButton *m_issues;
        QStackedWidget *m_definitions;
        QPlainTextEdit *m_archivedSource;
        QHBoxLayout *m_header;
        QLabel *m_status;
        QLabel *m_context;
        QLabel *m_hint;
        QLabel *m_outputLabel;
        QPushButton *m_clear;
        QPushButton *m_stop;
        QPlainTextEdit *m_console;
        QProcess *m_process;
        QTimer *m_refresh;
        QAction *m_startAction = nullptr;
        QAction *m_feaAction = nullptr;
        QAction *m_openResult = nullptr;
        QAction *m_openScript = nullptr;
        QList<QAction *> m_documentActions;
        QAction *m_exportStep = nullptr;
        QAction *m_exportInp = nullptr;
        QString m_archiveName;
        QString m_cadDirectory;
        QTemporaryDir m_inputs;
        QString m_path;
        QString m_base;
        QString m_pendingResult;
        std::optional<QString> m_startingTask;
        QString m_runStatus;
        QString m_taskLabel;
        QByteArray m_partial;
        QSet<QString> m_consoleHeaders;
        bool m_appending = false;
        bool m_chinese;
        bool m_checking = false;
        bool m_stopping = false;

        QString text(const char *en, const char *zh) const;
        void language(bool chinese);
        void setHeaderText(QLabel *label, const QString &value);
        void updateStatus();
        void updateIssues();
        void convertPart(const QString &name);
        void showIssues();
        void buildMenus();
        void applyTheme();
        void choose(const QString &path);
        void setDefinition(const TaskFile &input, bool archived);
        void showAnalysis(const QString &directory, int iteration);
        void showTemplate();
        void exportScript();
        void exportStep(const QString &name = {});
        void start(bool check, int fromStep = 0);
        void launch(const QString &program, const QStringList &arguments, const QString &label, bool check, bool resume,
                    const QString &scriptFolder = {});
        void processOutput(bool flush = false);
        bool stop(bool confirm = true);
        bool save(bool saveAs = false, bool portable = false);
        bool discard();
    };
}
