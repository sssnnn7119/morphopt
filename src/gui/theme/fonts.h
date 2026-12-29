#pragma once

#include <QFont>

class QWidget;

namespace morphopt::gui
{
    /// Read the effective font for body, tree, heading, code or chart text.
    QFont roleFont(const QString &role);

    /// Reload saved roles and refresh the application and existing widgets.
    void applyFonts();

    /// Preview per-role font choices and persist changes on Apply or Confirm.
    void editFonts(QWidget *parent, bool chinese);
}
