#pragma once

#include <QStringDecoder>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;

namespace morphopt::gui
{
    /// Poll only the selected log. New writes must not steal a user's text selection or scroll position.
    class LiveLog final : public QWidget
    {
    public:
        explicit LiveLog(QWidget *p_parent);
        void setLanguage(bool p_chinese);
        void refresh(const QString &p_directory);

    private:
        QString m_logDirectory;
        QString m_file;
        QStringDecoder m_decoder{QStringDecoder::Utf8};
        qint64 m_offset = 0;
        qint64 m_modified = -1;
        QLabel *m_label;
        QComboBox *m_files;
        QCheckBox *m_follow;
        QPlainTextEdit *m_text;
        void read();
        bool canFollow() const;
    };
}
