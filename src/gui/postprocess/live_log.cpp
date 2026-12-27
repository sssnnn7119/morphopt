#include "live_log.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QHBoxLayout>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace morphopt::gui
{
    LiveLog::LiveLog(QWidget *p_parent) : QWidget(p_parent)
    {
        auto layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto controls = new QHBoxLayout;
        m_label = new QLabel;
        controls->addWidget(m_label);
        m_files = new QComboBox;
        m_files->setEnabled(false);
        m_files->setObjectName("resultLogFiles");
        m_files->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_follow = new QCheckBox;
        m_follow->setChecked(true);
        controls->addWidget(m_files, 1);
        controls->addWidget(m_follow);
        layout->addLayout(controls);
        m_text = new QPlainTextEdit;
        m_text->setObjectName("resultLogText");
        m_text->setReadOnly(true);
        m_text->setMaximumBlockCount(15000);
        m_text->setLineWrapMode(QPlainTextEdit::NoWrap);

        layout->addWidget(m_text, 1);

        connect(m_files, &QComboBox::currentIndexChanged, this, &LiveLog::read);
        auto scroll = m_text->verticalScrollBar();
        // The horizontal scrollbar can change the range after the text has already been inserted.
        connect(scroll, &QScrollBar::rangeChanged, this,
                [this, scroll, previous = scroll->maximum()](int, int maximum) mutable
                {
                    const bool atEnd = scroll->value() == previous;
                    previous = maximum;
                    if (atEnd && canFollow())
                    {
                        scroll->setValue(maximum);
                    }
                });
        connect(m_follow, &QCheckBox::toggled, this,
                [scroll](bool follow)
                {
                    if (follow)
                    {
                        scroll->setValue(scroll->maximum());
                    }
                });
    }

    void LiveLog::setLanguage(bool p_chinese)
    {
        m_label->setText(p_chinese ? "日志文件" : "Log file");
        m_follow->setText(p_chinese ? "自动滚动" : "Auto-scroll");
        m_follow->setToolTip(
            p_chinese ? "向上滚动、拖动滚动条或选择文字时暂停跟随；返回底部并取消文字选择后恢复。取消勾选可关闭跟随。"
                      : "Following pauses while scrolling up, dragging the scrollbar, or selecting text. Return to the "
                        "bottom and clear the selection to resume. Uncheck to disable following.");
        m_text->setPlaceholderText(
            p_chinese ? "当前任务尚无 .log 文件。运行后将自动显示日志。"
                      : "No .log files are available for this task yet. Logs will appear during the run.");
    }

    void LiveLog::refresh(const QString &p_directory)
    {
        if (p_directory.isEmpty())
        {
            m_files->clear();
            m_files->setEnabled(false);
            m_logDirectory.clear();
            m_text->clear();
            m_file.clear();
            return;
        }
        const auto root = QDir(p_directory).filePath("log");
        const auto logs = QDir(root).entryList({"*.log"}, QDir::Files, QDir::Name);
        const auto next = root != m_logDirectory ? QString() : m_files->currentText();
        bool changed = root != m_logDirectory || logs.size() != m_files->count();
        for (int i = 0; !changed && i < logs.size(); ++i)
        {
            changed = logs[i] != m_files->itemText(i);
        }
        if (changed)
        {
            m_logDirectory = root;
            const QSignalBlocker block(m_files);
            m_files->clear();
            for (const auto &name : logs)
            {
                const auto path = QDir(root).filePath(name);
                m_files->addItem(name, path);
                m_files->setItemData(m_files->count() - 1, QDir::toNativeSeparators(path), Qt::ToolTipRole);
            }
            if (logs.contains(next))
            {
                m_files->setCurrentText(next);
            }
            else if (logs.contains("morphopt.log"))
            {
                m_files->setCurrentText("morphopt.log");
            }
            m_files->setEnabled(!logs.isEmpty());
        }
        read();
    }

    void LiveLog::read()
    {
        if (m_files->currentText().isEmpty())
        {
            m_text->clear();
            m_files->setToolTip({});
            m_file.clear();
            return;
        }
        const auto path = m_files->currentData().toString();
        m_files->setToolTip(QDir::toNativeSeparators(path));
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly))
        {
            m_file.clear();
            m_text->setPlainText(input.errorString());
            return;
        }
        const auto size = input.size();
        const auto modified = input.fileTime(QFile::FileModificationTime).toMSecsSinceEpoch();
        if (m_file == path && size == m_offset && modified == m_modified)
        {
            return;
        }
        constexpr qint64 limit = 1024 * 1024;
        const bool reset = m_file != path || size <= m_offset || size - m_offset > limit;
        if (reset)
        {
            m_file = path;
            m_offset = std::max<qint64>(0, size - limit);
            m_decoder.resetState();
            m_text->clear();
        }
        if (!input.seek(m_offset))
        {
            return;
        }
        auto chunk = input.read(limit);
        if (reset && m_offset > 0)
        {
            // Skip the first partial line, but keep the tail of a very long single-line log.
            const auto newline = chunk.indexOf('\n');
            if (newline >= 0)
            {
                chunk.remove(0, newline + 1);
            }
        }
        m_offset = input.pos();
        m_modified = modified;
        auto scroll = m_text->verticalScrollBar();
        const auto position = scroll->value();
        const auto horizontal = m_text->horizontalScrollBar()->value();
        // A text cursor tracks the same line when the bounded document trims old blocks.
        auto anchor = m_text->cursorForPosition(QPoint());
        anchor.setKeepPositionOnInsert(true);
        const auto offset = position - anchor.blockNumber();
        const bool follow = canFollow() && (reset || position == scroll->maximum());
        QTextCursor cursor(m_text->document());
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(m_decoder.decode(chunk));
        scroll->setValue(follow ? scroll->maximum() : anchor.blockNumber() + offset);
        m_text->horizontalScrollBar()->setValue(horizontal);
    }

    bool LiveLog::canFollow() const
    {
        return m_follow->isChecked() && !m_text->textCursor().hasSelection() &&
               !m_text->verticalScrollBar()->isSliderDown();
    }
}
