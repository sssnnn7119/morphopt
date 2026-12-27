#include "definition_editor.h"
#include "case_deletion.h"
#include "../model/definition.h"

#include <QMessageBox>
#include <QPushButton>
#include <QSet>

namespace morphopt::gui
{
    using namespace definition;

    void DefinitionEditor::deleteCases(const QString &name, const QString &termPath)
    {
        const auto objective = section(m_document, "objective");
        const auto cases = section(m_document, "steps");
        const auto stepValues = cases + "/params/step_values";
        const auto generated = cases + "/params/generated_by";
        const auto solver = section(m_document, "solver") + "/params/task_step_list";
        const auto variables = objective + "/params/objective_function/variables";
        const auto expression = objective + "/params/objective_function/expression";
        auto [affected, retained, candidates, owners] = caseReferences(m_document, termPath, name);
        const auto groups = get(m_document, solver).toArray();
        bool remove = !termPath.isEmpty();
        if (!name.isEmpty() && !affected.isEmpty())
        {
            QMessageBox dialog(QMessageBox::Question, t("Load cases", "载荷工况"),
                               t("Load case “%1” is used by %2 objectives or metrics. Delete them too?\nKeeping the "
                                 "objectives clears their case references, including the full case list of each "
                                 "workspace objective. The case is also removed from the solver groups.",
                                 "工况“%1”被 %2 "
                                 "个目标或指标引用。是否同时删除这些目标或指标？\n保留时，将清空相应的工况引用；工作空"
                                 "间目标的工况列表整体清空。求解器任务组中的该工况同时移除。")
                                   .arg(name)
                                   .arg(affected.size()),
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

        auto next = m_document;
        auto generatedBy = get(next, generated).toObject();
        QSet<QString> discarded;
        if (!name.isEmpty())
        {
            discarded.insert(name);
        }
        if (remove)
        {
            QStringList unused;
            for (const auto &id : m_order)
            {
                if (owners.contains(generatedBy.value(id).toString()))
                {
                    candidates.insert(id);
                    generatedBy.remove(id);
                }
                if (id != name && candidates.contains(id) && !retained.contains(id))
                {
                    unused << id;
                }
            }
            const auto cleanup = confirmCaseCleanup(this, unused, m_chinese);
            if (!cleanup.has_value())
            {
                return;
            }
            if (*cleanup)
            {
                for (const auto &id : unused)
                {
                    discarded.insert(id);
                }
            }
        }
        for (const auto &path : affected)
        {
            if (remove)
            {
                const bool native = path.contains("/objective_terms/");
                if ((native || path.startsWith(variables + "/")) && get(next, expression).isString())
                {
                    const auto key = path.section('/', -1);
                    const auto id = native ? "term_" + key : key;
                    auto text = get(next, expression).toString();
                    const auto names = objectiveNames(get(next, objective + "/params"));
                    auto references = objectiveMetrics(text, names);
                    if (names.size() == 1)
                    {
                        text.clear();
                    }
                    else if (text == references.join(" + "))
                    {
                        // Keep the editor's default sum in the original insertion order.
                        references.removeAll(id);
                        text = references.join(" + ");
                    }
                    else
                    {
                        // Preserve custom expressions and flag each missing operand.
                        replaceObjectiveReference(text, id, "?");
                    }
                    if (native)
                    {
                        const auto count = get(next, path.section('/', 0, -2)).toArray().size();
                        for (int i = key.toInt() + 1; i < count; ++i)
                        {
                            replaceObjectiveReference(text, "term_" + QString::number(i),
                                                      "term_" + QString::number(i - 1));
                        }
                    }
                    next = put(next, expression, text);
                }
                next = put(next, path, QJsonValue::Undefined);
            }
            else
            {
                auto term = get(next, path).toObject();
                if (term.contains("step_name"))
                {
                    term["step_name"] = "";
                }
                if (term.contains("step"))
                {
                    term["step"] = "";
                }
                if (term.contains("case_names"))
                {
                    term["case_names"] = QJsonArray{};
                }
                if (term.contains("steps"))
                {
                    QJsonArray selected;
                    for (const auto &step : term.value("steps").toArray())
                    {
                        if (step != name)
                        {
                            selected.append(step);
                        }
                    }
                    term["steps"] = selected;
                }
                next = put(next, path, term);
            }
        }
        for (const auto &id : discarded)
        {
            next = put(next, child(stepValues, id), QJsonValue::Undefined);
            generatedBy.remove(id);
        }
        if (get(next, generated).isObject())
        {
            next = put(next, generated, generatedBy);
        }
        if (!groups.isEmpty())
        {
            QJsonArray updated;
            for (const auto &group : groups)
            {
                QJsonArray kept;
                for (const auto &step : group.toArray())
                {
                    if (!discarded.contains(step.toString()))
                    {
                        kept.append(step);
                    }
                }
                if (!kept.isEmpty())
                {
                    updated.append(kept);
                }
            }
            next = put(next, solver, updated);
        }
        commit(next, t("Delete ", "删除 ") + (name.isEmpty() ? t("objective term", "目标项") : name),
               name.isEmpty() ? objective : cases);
    }
}
