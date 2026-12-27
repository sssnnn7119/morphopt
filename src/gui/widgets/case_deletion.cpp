#include "case_deletion.h"

#include <QAbstractButton>
#include <QMessageBox>

namespace morphopt::gui
{
    std::optional<bool> confirmCaseCleanup(QWidget *parent, const QStringList &cases, bool chinese)
    {
        if (cases.isEmpty())
        {
            return false;
        }
        QMessageBox dialog(parent);
        dialog.setIcon(QMessageBox::Question);
        dialog.setWindowTitle(chinese ? "清理未引用工况" : "Remove unreferenced load cases");
        dialog.setText(QString(chinese ? "删除目标后，相关的 %1 个工况将不再被引用。是否一并删除？工况名称见详细信息。"
                                       : "Removing these terms leaves %1 related load cases unreferenced. Delete these "
                                         "cases as well? See details for their names.")
                           .arg(cases.size()));
        dialog.setDetailedText(cases.join('\n'));
        dialog.setStandardButtons(QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
        dialog.button(QMessageBox::Yes)->setText(chinese ? "删除工况" : "Delete cases");
        dialog.button(QMessageBox::No)->setText(chinese ? "保留工况" : "Keep cases");
        dialog.setDefaultButton(QMessageBox::No);
        const auto answer = dialog.exec();
        if (answer != QMessageBox::Yes && answer != QMessageBox::No)
        {
            return std::nullopt;
        }
        return answer == QMessageBox::Yes;
    }
}
