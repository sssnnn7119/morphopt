#pragma once

#include <QStringList>
#include <optional>

class QWidget;

namespace morphopt::gui
{
    /// Return true to remove the cases, false to retain them, or nullopt to cancel the edit.
    std::optional<bool> confirmCaseCleanup(QWidget *parent, const QStringList &cases, bool chinese);
}
