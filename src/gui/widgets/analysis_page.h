#pragma once
#include "visualization/viewport.h"
#include <QCache>
#include <QTemporaryDir>
#include <memory>

class QComboBox;
class QDoubleSpinBox;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QCheckBox;
class QGroupBox;
class QTabWidget;
class QLabel;
class QPushButton;
class QPlainTextEdit;
class QProcess;
class QDialog;

namespace morphopt::gui
{
    class AnalysisExport;

    /// Inspect archived cases and independent solutions of the selected iteration.
    class AnalysisPage final : public QWidget
    {
        Q_OBJECT
    public:
        explicit AnalysisPage(QWidget *parent = nullptr);
        ~AnalysisPage() override;
        void setLanguage(bool chinese);
        bool openIteration(const QString &directory, int iteration);
        bool busy() const;
        void clearResult();
        bool pinned() const;
        Viewport *viewport() const { return m_view; }
        bool hasVisibleCase() const;
        /// Render another iteration without replacing the selected case or any private solutions.
        void showAnimationFrame(int step, const QTemporaryDir &workspace, QDialog *progress = nullptr);

    signals:
        void busyChanged(bool pinned);

    private:
        struct Layer
        {
            QString name;
            QString output;
            QString time;
            QString log;
            AnalysisModel view;
            QStringList edits;
        };
        void selectLayer(QTreeWidgetItem *item);
        void addLayer(const QString &name, const QString &output = {});
        QJsonObject caseRequest(const QString &name, int step) const;
        void request(bool solve, int index = -1);
        void display(bool keepLog = false);
        void showField();
        void updateStyle();
        void updateControls();
        QTemporaryDir m_directory;
        // Only inactive iterations count against the scratch cache budget (KiB).
        QCache<QStringList, QTemporaryDir> m_frames{256 * 1024};
        std::unique_ptr<QTemporaryDir> m_frame;
        QStringList m_sources;
        QString m_folder;
        QList<Layer> m_layers;
        QHash<int, QList<Layer>> m_private;
        bool m_stopped = false;
        int m_step = 0;
        int m_originals = 0;
        int m_serial = 0;
        int m_requested = -1;
        bool m_chinese = false;
        bool m_solving = false;
        Viewport *m_view;
        QProcess *m_process;
        QTreeWidget *m_cases;
        QComboBox *m_field;
        QDoubleSpinBox *m_opacity;
        QCheckBox *m_light;
        QCheckBox *m_contour;
        QCheckBox *m_edges;
        QCheckBox *m_deformed;
        QTableWidget *m_loads;
        QGroupBox *m_group;
        QTabWidget *m_tabs;
        QPlainTextEdit *m_outputLog;
        QLabel *m_stepLabel;
        QLabel *m_fieldLabel;
        QLabel *m_average;
        QLabel *m_opacityLabel;
        QLabel *m_lightLabel;
        QLabel *m_contourLabel;
        QLabel *m_edgeLabel;
        QLabel *m_hint;
        QPushButton *m_solve;
        QPushButton *m_stop;
        AnalysisExport *m_export;
    };
}
