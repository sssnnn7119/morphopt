#pragma once

#include <QWidget>

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QListWidget;
class QMenu;
class QPushButton;
class QSlider;
class QStackedWidget;
class QTableView;
class QTimer;

namespace morphopt::gui
{
    class History;
    class HistoryPlot;
    class LiveLog;
    class Viewport;

    /// Observe one optimization archive without loading its task or starting a solver.
    class ResultsPage final : public QWidget
    {
        Q_OBJECT
    public:
        explicit ResultsPage(QWidget *p_parent = nullptr);
        void setLanguage(bool p_chinese);
        void setAnalysisPage(QWidget *p_page);
        void showCases();

        /// Bind a run root or its desktop shortcut. Invalid paths preserve the previous selection.
        [[nodiscard]] bool openDirectory(const QString &p_directory);
        [[nodiscard]] QString directory() const { return m_directory; }
        [[nodiscard]] int iteration() const;
        [[nodiscard]] int lastIteration() const;
        [[nodiscard]] QMenu *exportMenu() const { return m_exportMenu; }
        void refresh();
        bool reset();

    signals:
        void selectionChanged(const QString &directory, int iteration);
        void analysisRequested(const QString &directory, int iteration);

    private:
        QString m_directory;
        qint64 m_size = -1;
        qint64 m_modified = -1;
        bool m_chinese = true;
        bool m_exporting = false;
        bool m_pinned = false;
        int m_row = -1;
        int m_displayed = -1;
        QString m_selection;
        QString m_metric = "objective";

        History *m_history;
        Viewport *m_viewport;
        HistoryPlot *m_plot;
        LiveLog *m_log;
        QListWidget *m_options;
        QStackedWidget *m_stack;
        QWidget *m_analysis = nullptr;
        QTableView *m_table;
        QLabel *m_curveLabel;
        QLabel *m_warning;
        QComboBox *m_curve;
        QGroupBox *m_iterations;
        QSlider *m_slider;
        QLabel *m_step;
        QCheckBox *m_follow;
        QPushButton *m_previous;
        QPushButton *m_next;
        QPushButton *m_export;
        QMenu *m_exportMenu;
        QAction *m_csv;
        QAction *m_chart;
        QAction *m_animation;
        QMenu *m_files;
        QTimer *m_playback;

        void syncFields();
        void syncOptions();
        void displaySelection();
        void select(int p_row);
        void fillArchiveMenu();
        void exportHistory();
        void exportChart();
        void exportAnimation();
        void exportError(const QString &p_file);
    };
}
