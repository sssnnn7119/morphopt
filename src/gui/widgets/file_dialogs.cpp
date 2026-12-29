#include "file_dialogs.h"

#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QStyle>
#include <QTimer>
#include <QToolButton>

namespace morphopt::gui
{
    namespace
    {
        void applyNavigationIcons(QFileDialog *dialog)
        {
            static const QHash<QString, QList<QLine>> lines{
                {"backButton", {{15, 5, 8, 12}, {8, 12, 15, 19}, {8, 12, 21, 12}}},
                {"forwardButton", {{9, 5, 16, 12}, {16, 12, 9, 19}, {3, 12, 16, 12}}},
                {"toParentButton", {{12, 20, 12, 7}, {7, 12, 12, 7}, {12, 7, 17, 12}}},
                {"newFolderButton",
                 {{3, 7, 9, 7},
                  {9, 7, 11, 10},
                  {11, 10, 21, 10},
                  {21, 10, 21, 19},
                  {21, 19, 3, 19},
                  {3, 19, 3, 7},
                  {12, 12, 12, 17},
                  {9, 14, 15, 14}}},
                {"listModeButton", {{9, 6, 21, 6}, {9, 12, 21, 12}, {9, 18, 21, 18}}},
                {"detailModeButton", {{3, 10, 21, 10}, {3, 15, 21, 15}, {9, 4, 9, 20}}}};
            for (auto *button : dialog->findChildren<QToolButton *>())
            {
                const auto name = button->objectName();
                if (!lines.contains(name))
                {
                    continue;
                }
                QPixmap icon(24, 24);
                icon.fill(Qt::transparent);
                QPainter painter(&icon);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setPen(
                    QPen(button->palette().color(QPalette::ButtonText), 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.drawLines(lines[name]);
                if (name == "listModeButton")
                {
                    for (int y : {6, 12, 18})
                    {
                        painter.drawEllipse(3, y - 1, 2, 2);
                    }
                }
                if (name == "detailModeButton")
                {
                    painter.drawRect(3, 4, 18, 16);
                }
                painter.end();
                button->setIcon(QIcon(icon));
                button->setIconSize({18, 18});
                button->setProperty("buttonLayout", "navigation");
                button->style()->unpolish(button);
                button->style()->polish(button);
            }
        }

        QStringList extensions(const QString &filter)
        {
            static const QRegularExpression pattern(R"(\*\.([A-Za-z0-9]+))");
            QStringList values;
            auto match = pattern.globalMatch(filter);
            while (match.hasNext())
            {
                values << match.next().captured(1).toLower();
            }
            return values;
        }
    }

    FileDialog::FileDialog(QWidget *parent, const QString &title, const QString &folder, bool save)
        : QFileDialog(parent, title, folder), m_chinese(QSettings().value("language", "zh-CN") == "zh-CN")
    {
        setOption(DontUseNativeDialog);
        setOption(DontConfirmOverwrite, save);
        setAcceptMode(save ? AcceptSave : AcceptOpen);
        setFileMode(save ? AnyFile : ExistingFile);
        setFilter(QDir::AllDirs | QDir::Files | QDir::NoDotAndDotDot);
        setLabelText(LookIn, m_chinese ? "位置：" : "Look in:");
        setLabelText(FileName, m_chinese ? "文件名：" : "File name:");
        setLabelText(FileType, m_chinese ? "文件类型：" : "Files of type:");
        setLabelText(Accept, save ? (m_chinese ? "保存" : "Save") : (m_chinese ? "打开" : "Open"));
        setLabelText(Reject, m_chinese ? "取消" : "Cancel");
        applyNavigationIcons(this);
        QTimer::singleShot(0, this, [this] { applyNavigationIcons(this); });
    }

    QString FileDialog::choose()
    {
        return exec() == Accepted ? selectedFiles().value(0) : QString();
    }

    QString FileDialog::getOpenFileName(QWidget *parent, const QString &title, const QString &folder,
                                        const QString &filters)
    {
        FileDialog picker(parent, title, folder);
        picker.setNameFilter(filters);
        return picker.choose();
    }

    QString FileDialog::getExistingDirectory(QWidget *parent, const QString &title, const QString &folder)
    {
        FileDialog picker(parent, title, folder);
        picker.setFileMode(Directory);
        picker.setOption(ShowDirsOnly);
        picker.setLabelText(FileName, picker.m_chinese ? "目录：" : "Directory:");
        return picker.choose();
    }

    QString FileDialog::getSaveDirectory(QWidget *parent, const QString &title, const QString &path)
    {
        const QFileInfo target(path);
        FileDialog picker(parent, title, target.absolutePath(), true);
        picker.setFilter(QDir::AllDirs | QDir::NoDotAndDotDot);
        picker.setLabelText(FileName, picker.m_chinese ? "目录名称：" : "Folder name:");
        picker.selectFile(target.fileName());
        return picker.choose();
    }

    QString FileDialog::getSaveFileName(QWidget *parent, const QString &title, const QString &path,
                                        const QString &filters, QString *selectedFilter)
    {
        const QFileInfo target(path);
        FileDialog picker(parent, title, target.absolutePath(), true);
        if (!filters.isEmpty())
        {
            picker.setNameFilter(filters);
        }
        const auto formats = extensions(filters);
        auto filename = target.fileName();
        if (!formats.isEmpty())
        {
            picker.setDefaultSuffix(formats.first());
            if (target.suffix().isEmpty())
            {
                filename += "." + formats.first();
            }
        }
        picker.selectFile(filename);
        connect(&picker, &QFileDialog::filterSelected, &picker,
                [&](const QString &label)
                {
                    const auto suffix = extensions(label).value(0);
                    const QFileInfo file(picker.selectedFiles().value(0));
                    picker.setDefaultSuffix(suffix);
                    if (!suffix.isEmpty() && formats.contains(file.suffix().toLower()))
                    {
                        picker.selectFile(file.completeBaseName() + "." + suffix);
                    }
                });
        auto chosen = picker.choose();
        if (chosen.isEmpty())
        {
            return {};
        }
        if (selectedFilter)
        {
            *selectedFilter = picker.selectedNameFilter();
        }
        const auto allowed = extensions(picker.selectedNameFilter());
        const QFileInfo selected(chosen);
        if (!allowed.isEmpty() && !allowed.contains(selected.suffix().toLower()))
        {
            if (formats.contains(selected.suffix().toLower()))
            {
                chosen.chop(selected.suffix().size() + 1);
            }
            chosen += "." + allowed.first();
        }
        if (QFileInfo::exists(chosen))
        {
            const bool zh = picker.m_chinese;
            QMessageBox question(QMessageBox::Warning, zh ? "确认覆盖" : "Confirm overwrite",
                                 QString(zh ? "文件 %1 已存在，是否覆盖？" : "File %1 already exists. Overwrite it?")
                                     .arg(QFileInfo(chosen).fileName()),
                                 QMessageBox::NoButton, parent);
            auto *yes = question.addButton(zh ? "是" : "Yes", QMessageBox::YesRole);
            auto *no = question.addButton(zh ? "否" : "No", QMessageBox::NoRole);
            question.setDefaultButton(no);
            question.setEscapeButton(no);
            question.exec();
            if (question.clickedButton() != yes)
            {
                return {};
            }
        }
        return chosen;
    }
}
