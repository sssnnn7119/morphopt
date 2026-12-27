#pragma once

#include <QFileDialog>

namespace morphopt::gui
{
    /// The same localized, themed file picker for the editor, analysis and results.
    class FileDialog final : public QFileDialog
    {
    public:
        FileDialog(QWidget *parent, const QString &title, const QString &folder, bool save = false);
        static QString getOpenFileName(QWidget *parent, const QString &title, const QString &folder,
                                       const QString &filters);
        static QString getExistingDirectory(QWidget *parent, const QString &title, const QString &folder);
        static QString getSaveDirectory(QWidget *parent, const QString &title, const QString &path);
        static QString getSaveFileName(QWidget *parent, const QString &title, const QString &path,
                                       const QString &filters = {}, QString *selectedFilter = nullptr);

    private:
        QString choose();
        bool m_chinese;
    };
}
