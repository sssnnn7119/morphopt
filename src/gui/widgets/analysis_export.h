#pragma once

#include <QGroupBox>
#include <QJsonObject>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QThread;

namespace morphopt::gui
{
    /// Select physical fields from an equilibrium or save an iteration's native model and results.
    class AnalysisExport final : public QGroupBox
    {
        Q_OBJECT
    public:
        explicit AnalysisExport(QWidget *p_parent = nullptr);
        ~AnalysisExport() override;
        void setLanguage(bool p_chinese);
        bool busy() const { return m_worker != nullptr; }
        void cancel(bool wait = false);

        /// Select the displayed result and its available export tables.
        /// @param[in] p_folder Directory containing model and equilibrium archives.
        /// @param[in] p_step One-based optimization iteration.
        /// @param[in] p_output Analysis output prefix, empty for edited loads.
        /// @param[in] p_case Original load case name.
        /// @param[in] report Mesh preview metadata for deferred table generation.
        void setResult(const QString &p_folder, int p_step, const QString &p_output, const QString &p_case = {},
                       const QJsonObject &report = {});
        void setAnalyses(const QStringList &p_prefixes);

        /// Export checked fields at the selected record location to CSV or NPZ.
        /// @param[in] p_path Destination filename including its extension.
        void writeTable(const QString &p_path) const;

        /// Copy archived cases and completed private solves into a new directory.
        /// @param[in] p_directory Parent directory for the bundle.
        /// @param[in] p_name Portable filename prefix.
        /// @return Published directory, with a numeric suffix if the name was already in use.
        [[nodiscard]] QString writeBundle(const QString &p_directory, const QString &p_name) const;

    signals:
        void exported(const QString &path);
        void busyChanged(bool running);
        void failed(const QString &reason);

    private:
        struct Request;
        Request selection() const;
        QThread *m_worker = nullptr;
        void start(const QString &path, const QString &name = {});
        void updateFields();
        void chooseTable();
        void chooseBundle();

        bool m_chinese = false;
        QString m_folder;
        QString m_output;
        QString m_case;
        QJsonObject m_archive;
        int m_step = 0;
        QStringList m_analyses;
        QLabel *m_label;
        QComboBox *m_location;
        QList<QCheckBox *> m_fields;
        QLabel *m_notice;
        QLabel *m_hint;
        QPushButton *m_data;
        QPushButton *m_native;
    };
}
