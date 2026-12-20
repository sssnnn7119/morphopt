#include "definition_editor.h"
#include "../model/definition.h"
#include <QCache>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QTreeWidget>
#include <cmath>
#include <numbers>

namespace morphopt::ui
{
    using namespace definition;
    namespace
    {
        // Only inspect callback syntax. External scripts remain the CLI's responsibility.
        QString callbackError(const QString &body, const QString &function)
        {
            static QCache<QString, QString> parsed(16);
            const auto key = function + "\n" + body;
            if (auto cached = parsed.object(key))
            {
                return *cached;
            }
#ifdef Q_OS_WIN
            const auto command = qEnvironmentVariable("MORPHOPT_PYTHON", "python.exe");
#else
            const auto command = qEnvironmentVariable("MORPHOPT_PYTHON", "python3");
#endif
            QProcess process;
            process.start(command, {"-I", "-S", "-c", QString::fromLatin1(R"PY(
import ast, json, sys
body, function = json.loads(sys.stdin.buffer.read())
try:
    tree = ast.parse(body)
    if not any(isinstance(item, ast.FunctionDef) and item.name == function for item in tree.body):
        print(function + " ?")
except (SyntaxError, ValueError) as error:
    print(error)
)PY")});
            if (!process.waitForStarted(1500))
            {
                return process.errorString();
            }
            process.write(QJsonDocument(QJsonArray{body, function}).toJson(QJsonDocument::Compact));
            process.closeWriteChannel();
            if (!process.waitForFinished(3000))
            {
                process.kill();
                process.waitForFinished(500);
                return process.errorString();
            }
            const auto error =
                QString::fromUtf8(process.exitCode() ? process.readAllStandardError() : process.readAllStandardOutput())
                    .trimmed();
            parsed.insert(key, new QString(error));
            return error;
        }
    }
    void DefinitionEditor::updateIssues()
    {
        QHash<QString, QStringList> issues;
        for (const auto &[path, text] : diagnostics())
        {
            issues[path] << text;
        }
        QSet<QTreeWidgetItem *> marked;
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        {
            const auto path = (*it)->data(0, Qt::UserRole).toString();
            if (!issues.contains(path))
            {
                continue;
            }
            for (auto *entry = *it; entry; entry = entry->parent())
            {
                marked.insert(entry);
            }
        }
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        {
            (*it)->setData(0, Qt::UserRole + 2, marked.contains(*it));
        }
    }

    QStringList DefinitionEditor::issues() const
    {
        QStringList errors;
        for (const auto &entry : diagnostics())
        {
            errors << entry.second;
        }
        return errors;
    }

    QList<QPair<QString, QString>> DefinitionEditor::diagnostics() const
    {
        QList<QPair<QString, QString>> errors;
        if (m_document.value("label").toString().trimmed().isEmpty())
        {
            errors.append({"/root", t("Empty task label", "任务名称为空")});
        }
        if (names(m_document, "part").isEmpty())
        {
            errors.append({section(m_document, "geometry"), t("Add a part", "请添加部件")});
        }
        if (names(m_document, "case").isEmpty())
        {
            errors.append({section(m_document, "steps"), t("Add a load case", "请添加载荷工况")});
        }
        if (names(m_document, "material").isEmpty())
        {
            errors.append({section(m_document, "materials"), t("Add a material", "请添加材料")});
        }
        const auto updaters = get(m_document, section(m_document, "updater") + "/params");
        if (updaters["geometry"].toArray().isEmpty() && updaters["materials"].toArray().isEmpty())
        {
            errors.append({section(m_document, "updater"), t("Add an updater", "请添加子优化器")});
        }
        const auto objective = get(m_document, section(m_document, "objective") + "/params");
        if (objective["objective_function"]["variables"].toObject().isEmpty() &&
            objective["objective_terms"].toArray().isEmpty())
        {
            errors.append({section(m_document, "objective"), t("Add an objective", "请添加目标函数")});
        }
        const auto objectivePath = section(m_document, "objective");
        const auto cases = get(m_document, section(m_document, "steps") + "/params/step_values").toObject();
        const auto channels = amplitudes(m_document);
        const auto invalid = [&](const QString &path, const QString &field)
        { errors.append({path, t("Invalid value · ", "参数无效 · ") + field}); };
        for (const auto &id : cases.keys())
        {
            const auto owner = child(section(m_document, "steps") + "/params/step_values", id);
            const auto values = cases[id].toObject();
            if (id.trimmed().isEmpty())
            {
                invalid(owner, "name");
            }
            for (const auto &key : values.keys())
            {
                const auto amplitudes = values[key].toArray();
                if (!channels.contains(key) || amplitudes.size() != channels[key].toArray().size())
                {
                    invalid(owner, key);
                    continue;
                }
                for (const QJsonValue item : amplitudes)
                {
                    if (!item.isDouble())
                    {
                        invalid(owner, key);
                        break;
                    }
                }
                if (names(m_document, "SingleDoFJoint").contains(key) ||
                    names(m_document, "SphericalJoint").contains(key))
                {
                    if (amplitudes.at(0).toDouble() <= 0)
                    {
                        invalid(owner, key + " stiffness");
                    }
                    if (amplitudes.size() > 4 && std::all_of(amplitudes.begin() + 4, amplitudes.end(),
                                                             [](QJsonValue v) { return v.toDouble() == 0; }))
                    {
                        invalid(owner, key + " direction");
                    }
                }
            }
        }
        QSet<QString> assigned;
        const auto solverPath = section(m_document, "solver");
        for (const QJsonValue group : get(m_document, solverPath + "/params/task_step_list").toArray())
        {
            if (!group.isArray())
            {
                invalid(solverPath, "task_step_list");
            }
            for (const QJsonValue entry : group.toArray())
            {
                const auto id = entry.toString();
                if (!cases.contains(id) || assigned.contains(id))
                {
                    invalid(solverPath, "task_step_list · " + id);
                }
                assigned.insert(id);
            }
        }
        const auto function = objective["objective_function"];
        if (function.isObject())
        {
            const auto vars = function["variables"].toObject();
            const auto expression = function["expression"].toString();
            static const QRegularExpression formula(R"(^\s*[+-]?\s*[A-Za-z_]\w*(?:\s*[+-]\s*[A-Za-z_]\w*)*\s*$)");
            static const QRegularExpression identifier(R"(^[A-Za-z_]\w*$)");
            const auto terms = expression.split(QRegularExpression("[+\\s-]+"), Qt::SkipEmptyParts);
            const auto keys = vars.keys();
            if (!formula.match(expression).hasMatch() ||
                QSet<QString>(terms.begin(), terms.end()) != QSet<QString>(keys.begin(), keys.end()))
            {
                invalid(objectivePath, "expression");
            }
            for (const auto &key : keys)
            {
                const auto variable = vars[key].toObject();
                if (variable["type"] == "displacement")
                {
                    continue;
                }
                if (variable["type"] != "python")
                {
                    invalid(objectivePath, key + ".type");
                    continue;
                }
                const auto callback = variable["function"].toString();
                if (!identifier.match(callback).hasMatch())
                {
                    invalid(objectivePath, key + ".function");
                }
                if (variable.contains("source") == variable.contains("file"))
                {
                    invalid(objectivePath, key + ".file / source");
                }
                else if (variable.contains("source"))
                {
                    const auto error = callbackError(variable["source"].toString(), callback);
                    if (!error.isEmpty())
                    {
                        invalid(objectivePath, key + " · " + error);
                    }
                }
                QSet<QString> seen;
                for (const QJsonValue id : variable["steps"].toArray())
                {
                    if (!cases.contains(id.toString()) || seen.contains(id.toString()))
                    {
                        invalid(objectivePath, key + ".steps · " + id.toString());
                    }
                    seen.insert(id.toString());
                }
                QJsonArray loads;
                for (const QJsonValue pair : variable["loads"].toArray())
                {
                    const int index = pair[1].toInt(-1);
                    if (pair.toArray().size() != 2 || index < 0 ||
                        index >= channels[pair[0].toString()].toArray().size() || loads.contains(pair))
                    {
                        invalid(objectivePath, key + ".loads");
                        break;
                    }
                    loads.append(pair);
                }
            }
        }
        else if (!objective["objective_terms"].toArray().isEmpty())
        {
            bool positive = false;
            int i = 0;
            for (const QJsonValue term : objective["objective_terms"].toArray())
            {
                const auto path = objectivePath + "/params/objective_terms/" + QString::number(i++);
                const double weight = term["weight"].isUndefined() ? 1 : term["weight"].toDouble(-1);
                if (weight < 0)
                {
                    invalid(path, "weight");
                }
                positive = positive || weight > 0;
                if (term["type"] == "workspace")
                {
                    if (term["normalization"].toDouble(1) <= 0)
                    {
                        invalid(path, "normalization");
                    }
                    for (const QJsonValue id : term["case_names"].toArray())
                    {
                        if (!cases.contains(id.toString()))
                        {
                            invalid(path, "case_names");
                        }
                    }
                }
            }
            if (!positive)
            {
                invalid(objectivePath, "weight");
            }
            for (const QJsonValue load : objective["jacobian_needed"].toArray())
            {
                if (!channels.contains(load.toString()))
                {
                    invalid(objectivePath, "jacobian_needed");
                }
            }
        }
        for (const QString group : {"geometry", "materials"})
        {
            int i = 0;
            for (const QJsonValue cfg : updaters[group].toArray())
            {
                const auto owner = section(m_document, "updater") + "/params/" + group + "/" + QString::number(i++);
                const auto strategy = cfg["update_strategy"];
                const auto type = strategy["type"].toString("FixedUpdate");
                if (spec("strategy", type).isEmpty() || (group == "materials" && type != "FixedUpdate"))
                {
                    invalid(owner, "update_strategy");
                }
                if (cfg["max_step_iter"].toInt(50) < 1)
                {
                    invalid(owner, "max_step_iter");
                }
                if (cfg["max_step_length"].toDouble(.5) < 0)
                {
                    invalid(owner, "max_step_length");
                }
                if (type == "AdaptiveShapeUpdate")
                {
                    const auto params = strategy["params"];
                    const auto initial = params["initial_tolerance"].toDouble(.05);
                    const auto final = params["final_tolerance"].toDouble(0);
                    if (final < 0 || final > initial || initial >= 1. / 3)
                    {
                        invalid(owner, "0 ≤ final_tolerance ≤ initial_tolerance < 1/3");
                    }
                    if (params["weight_change_limit"].toDouble(10) <= 1)
                    {
                        invalid(owner, "weight_change_limit > 1");
                    }
                    for (const QString key : {"tightening_increment", "violation_tolerance"})
                    {
                        if (params[key].toDouble(1) <= 0)
                        {
                            invalid(owner, key + " > 0");
                        }
                    }
                }
                int j = 0;
                for (const QJsonValue rule : cfg["constraints"].toArray())
                {
                    const auto path = owner + "/constraints/" + QString::number(j++);
                    if (rule["type"] != "Fairness")
                    {
                        continue;
                    }
                    const auto limit = rule["params"]["max_curvature"].toDouble();
                    if (limit <= 0)
                    {
                        invalid(path, "max_curvature > 0");
                        continue;
                    }
                    int partIndex = 0;
                    for (const QJsonValue part :
                         get(m_document, section(m_document, "geometry") + "/children").toArray())
                    {
                        const auto partPath =
                            section(m_document, "geometry") + "/children/" + QString::number(partIndex++);
                        if (part["name"] != cfg["part_name"])
                        {
                            continue;
                        }
                        int surfaceIndex = 0;
                        for (const QJsonValue surface : part["children"].toArray())
                        {
                            const auto surfacePath = partPath + "/children/" + QString::number(surfaceIndex++);
                            const auto params = surface["params"];
                            const auto radius = params["r0"].toDouble();
                            if (surface["kind"] != "surface" || !params["is_updatable"].toBool() || radius <= 0)
                            {
                                continue;
                            }
                            const auto sphere = params["type"] == "cpgeo_sphere";
                            const auto wavelength = params["perturbation_L"].toDouble();
                            double curvature = (sphere ? 2. : 1.) / (radius * radius);
                            if (!sphere && wavelength > 0)
                            {
                                const auto axial = radius * .04 * std::pow(2 * std::numbers::pi / wavelength, 2);
                                curvature = 1 / std::pow(radius * 1.04, 2) + axial * axial;
                            }
                            if (curvature > limit * (1 + 1e-9))
                            {
                                const auto msg = t("Initial curvature exceeds the limit", "初始曲率超过上限") +
                                                 QString(" · %1 > %2").arg(curvature).arg(limit);
                                errors.append({path, msg});
                                errors.append({surfacePath, msg});
                            }
                        }
                    }
                }
            }
        }
        const auto visit = [&](const auto &self, const QJsonValue &v, const QString &path, QString owner) -> void
        {
            if (v.isArray())
            {
                int i = 0;
                for (const QJsonValue member : v.toArray())
                {
                    self(self, member, child(path, QString::number(i++)), owner);
                }
                return;
            }
            if (!v.isObject())
            {
                return;
            }
            const auto obj = v.toObject();
            if (obj.contains("kind") && obj.contains("params"))
            {
                owner = path;
            }
            if (obj["type"] == "python" && obj["steps"].toArray().isEmpty())
            {
                errors.append({section(m_document, "objective"),
                               t("A Python variable needs load cases", "Python 变量需要指定工况")});
            }
            for (const auto &key : obj.keys())
            {
                const auto field = obj.value(key);
                if ((key == "path_stl" || key == "mesh_file" || key == "file") &&
                    !QFileInfo(QDir(m_base), field.toString()).isFile())
                {
                    errors.append({owner, t("Missing asset · ", "缺少资产 · ") + field.toString()});
                }
                if (field.isString())
                {
                    QString family;
                    if (key == "part_name")
                    {
                        family = "part";
                    }
                    if (key == "material_name")
                    {
                        family = "material";
                    }
                    if (key == "reference_point" || key == "reference_point_name" || key.startsWith("rp_name"))
                    {
                        family = "ReferencePoint";
                    }
                    if (key.startsWith("instance_name"))
                    {
                        family = "instance";
                    }
                    if (key == "step" || key == "step_name")
                    {
                        family = "case";
                    }
                    if (!family.isEmpty() && !names(m_document, family).contains(field.toString()))
                    {
                        errors.append(
                            {owner, t("Unknown reference · ", "引用无效 · ") + key + " = " + field.toString()});
                    }
                }
                else
                {
                    self(self, field, child(path, key), owner);
                }
            }
        };
        visit(visit, m_document, {}, "/root");
        return errors;
    }
}
