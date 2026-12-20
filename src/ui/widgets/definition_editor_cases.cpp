#include "definition_editor.h"
#include "case_deletion.h"
#include "../model/definition.h"

#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>

namespace morphopt::ui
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
        QStringList paths;
        for (const auto &id : get(m_document, variables).toObject().keys())
        {
            paths << child(variables, id);
        }
        for (const QString &group : {"objective_terms", "metrics_terms"})
        {
            const auto path = objective + "/params/" + group;
            // Erase from the end, preserving the paths of surviving array entries.
            for (int i = get(m_document, path).toArray().size() - 1; i >= 0; --i)
            {
                paths << child(path, QString::number(i));
            }
        }
        QStringList affected;
        QSet<QString> retained, candidates, owners;
        for (const auto &path : paths)
        {
            const auto term = get(m_document, path);
            QSet<QString> references;
            for (const auto &key : {"step", "step_name"})
            {
                if (term[key].isString())
                {
                    references.insert(term[key].toString());
                }
            }
            for (const auto &key : {"steps", "case_names"})
            {
                for (const auto &id : term[key].toArray())
                {
                    references.insert(id.toString());
                }
            }
            if (path == termPath || (!name.isEmpty() && references.contains(name)))
            {
                affected << path;
                candidates.unite(references);
                if (term["id"].isString())
                {
                    owners.insert(term["id"].toString());
                }
            }
            else
            {
                retained.unite(references);
            }
        }
        const auto groups = get(m_document, solver).toArray();
        for (const auto &group : groups)
        {
            for (const auto &item : group.toArray())
            {
                retained.insert(item.toString());
            }
        }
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
                if (path.startsWith(variables + "/"))
                {
                    const auto id = path.section('/', -1);
                    auto text = get(next, expression).toString();
                    text.remove(QRegularExpression("(?:[+-]\\s*)?\\b" + QRegularExpression::escape(id) + "\\b"));
                    text = text.trimmed();
                    if (text.startsWith('+'))
                    {
                        text = text.mid(1).trimmed();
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
                    term["step_name"] = QJsonValue::Null;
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
