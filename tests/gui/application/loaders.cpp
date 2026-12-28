#include "application/editor_bindings.h"
#include "application/definitions.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <stdexcept>

namespace
{
    using namespace morphopt::gui::definition;
    void check(bool ok, const QString &failure)
    {
        if (!ok)
        {
            throw std::runtime_error(failure.toStdString());
        }
    }

    QJsonObject read(const QString &path)
    {
        QFile input(path);
        check(input.open(QIODevice::ReadOnly), path);
        return QJsonDocument::fromJson(input.readAll()).object();
    }

    void sections()
    {
        const QJsonArray geometry{node("geometry", "first"), node("geometry", "second"), 42};
        const auto [task, issues] = importDocument({{"root", QJsonObject{{"children", geometry}}},
                                                    {"quickstart", QJsonObject{{"layers", 2}}},
                                                    {"future", true}},
                                                   true);
        check(get(task, "/root/children").toArray().size() == 7 &&
                  get(task, section(task, "geometry") + "/name") == "first" &&
                  get(task, section(task, "steps") + "/params/step_values/load_case_1").isObject() &&
                  get(task, section(task, "solver") + "/params/task_step_list").isArray() &&
                  task["quickstart"]["layers"] == 2 && !task.contains("future"),
              "Missing or duplicate sections");
        const auto notes = issues.join("\n");
        check(notes.contains("采用默认值") && notes.contains("已跳过") && notes.contains("future"), notes);
        const auto [saved, warnings] = importDocument(task, false);
        check(saved == task && warnings.isEmpty(), "Recovered data must be stable after saving");
    }

    void damaged(QJsonObject source)
    {
        const auto geometry = section(source, "geometry") + "/children";
        auto children = get(source, geometry).toArray();
        children.append(QJsonValue::Null);
        children.append(node("part", "unsupported", "FuturePart"));
        children.append(node("part", "partial"));
        children.append(node("material", "wrong_parent", "HomogeneousMaterial"));
        source = put(source, geometry, children);
        source = put(source, geometry + "/0/params/fea_seed_size", 2.75);
        source = put(source, geometry + "/0/params/retired", true);

        const auto updater = section(source, "updater") + "/params/geometry/0";
        source = put(source, updater + "/code", "removed");
        source = put(source, updater + "/max_step_length", QJsonValue::Undefined);
        source = put(source, updater + "/update_strategy/params/old_schedule", 50);
        source = put(source, updater + "/update_strategy/params/violation_tolerance", QJsonValue::Undefined);
        source = put(source, updater + "/constraints",
                     QJsonDocument::fromJson(R"([
            {"type":"Fairness","params":{"retired":1}},
            {"type":"Unknown"},
            {"type":"Distance","params":{"min_distance":[[1.75]]}}
        ])")
                         .array());
        const auto relation =
            QJsonDocument::fromJson(
                R"([{"type":"CPGEORelation","surface_index":1,"related_surface_index":0,"params":{"pose":[1,0,0,0,0,0]}}])")
                .array();
        source = put(source, updater + "/symmetry_constraints", relation);

        const auto objective = section(source, "objective") + "/params/objective_terms";
        source = put(source, objective,
                     QJsonArray{QJsonObject{{"component", "ux"}, {"future", true}}, QJsonObject{{"type", "Unknown"}}});
        auto groups = get(source, "/root/children").toArray();
        groups.prepend(groups.takeAt(groups.size() - 1));
        const auto [task, issues] = importDocument(put(source, "/root/children", groups), false);
        check(!issues.isEmpty() && get(task, geometry).toArray().size() == 2 &&
                  get(task, geometry + "/0/params/fea_seed_size") == 2.75 &&
                  get(task, geometry + "/0/params/retired").isUndefined() &&
                  get(task, geometry + "/1/params/type") == "BoundaryPart",
              "Malformed typed definitions");
        const auto config = get(task, updater).toObject();
        const auto penalties = config["constraints"].toArray();
        check(!config.contains("code") && config["max_step_length"].toDouble() > 0 && penalties.size() == 2 &&
                  penalties.at(0)["params"] == defaults("penalty_term", "Fairness") &&
                  penalties.at(1)["params"]["min_distance"][0][0] == 1.75 &&
                  penalties.at(1)["params"]["min_distance"][1][0] == 2.5 &&
                  config["symmetry_constraints"] == relation &&
                  config["update_strategy"]["params"]["old_schedule"].isUndefined() &&
                  config["update_strategy"]["params"]["violation_tolerance"] == .1,
              "Updater defaults and related surfaces");
        const auto terms = get(task, objective).toArray();
        check(terms.size() == 1 && terms.at(0)["weight"] == 1. && terms.at(0)["direction"] == "target" &&
                  terms.at(0)["type"] == "displacement" && terms.at(0)["future"].isUndefined(),
              "Objective projection");
        const auto [fixed, notes] =
            importDocument(put(task, updater + "/update_strategy/type", "RetiredStrategy"), false);
        check(notes.join("\n").contains("RetiredStrategy") &&
                  get(fixed, updater + "/update_strategy/params") == defaults("strategy", "AdaptiveShapeUpdate"),
              "Invalid strategy must reset to the group default");
        const auto [again, repeated] = importDocument(fixed, false);
        check(fixed == again && repeated.isEmpty(), repeated.join("\n"));
    }
}
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    check(argc == 2, "Expected example directory");
    const QDir examples(app.arguments().at(1));
    const auto files = examples.entryList({"*.morph"}, QDir::Files);
    check(!files.empty(), "No task fixtures");
    for (const auto &name : files)
    {
        const auto task = read(examples.filePath(name));
        const auto [restored, issues] = importDocument(task, false);
        check(issues.isEmpty() && restored == task, name + " changed on import\n" + issues.join("\n"));
    }
    sections();
    damaged(read(examples.filePath("01_extension_actuator.morph")));
}
