#include "definition_editor.h"
#include "case_deletion.h"
#include "application/editor_bindings.h"
#include "application/definitions.h"

#include <QMessageBox>
#include <QPushButton>

namespace morphopt::gui
{
    using namespace definition;

    void DefinitionEditor::deleteCases(const QString &name, const QString &termPath)
    {
        const auto objective = section(m_document, "objective");
        const auto cases = section(m_document, "steps");
        auto task = fromQt(m_document);
        const auto refs = model::case_references(task, model::Path(termPath.toStdString()), name.toStdString());
        bool remove = !termPath.isEmpty();
        if (!name.isEmpty() && !refs.affected.empty())
        {
            QMessageBox dialog(QMessageBox::Question, t("Load cases", "载荷工况"),
                               t("Load case “%1” is used by %2 objectives or metrics. Delete them too?\nKeeping the "
                                 "objectives clears their case references, including the full case list of each "
                                 "workspace objective. The case is also removed from the solver groups.",
                                 "工况“%1”被 %2 "
                                 "个目标或指标引用。是否同时删除这些目标或指标？\n保留时，将清空相应的工况引用；工作空"
                                 "间目标的工况列表整体清空。求解器任务组中的该工况同时移除。")
                                   .arg(name)
                                   .arg(refs.affected.size()),
                               QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, this);
            dialog.button(QMessageBox::Yes)->setText(t("Delete objectives too", "同时删除目标"));
            dialog.button(QMessageBox::No)->setText(t("Keep objectives and clear references", "保留目标并清空工况"));
            dialog.setDefaultButton(QMessageBox::No);
            const auto reply = dialog.exec();
            if (reply != QMessageBox::Yes && reply != QMessageBox::No)
            {
                return;
            }
            remove = reply == QMessageBox::Yes;
        }

        bool cleanup = false;
        if (remove)
        {
            const auto choice = confirmCaseCleanup(this, strings(refs.unused), m_chinese);
            if (!choice)
            {
                return;
            }
            cleanup = *choice;
        }
        refs.apply(task, remove, cleanup);
        commit(toQt(task), t("Delete ", "删除 ") + (name.isEmpty() ? t("objective term", "目标项") : name),
               name.isEmpty() ? objective : cases);
    }
}
