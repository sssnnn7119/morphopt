#include "model/validation.h"
#include "model/python.h"
#include "model/quickstart.h"
#include "model/task_io.h"
#include <algorithm>
#include <fstream>
#include <random>
#include <stdexcept>

namespace
{
    using namespace morphopt;
    namespace fs = std::filesystem;

    void check(bool ok, const std::string &failure)
    {
        if (!ok)
        {
            throw std::runtime_error(failure);
        }
    }

    void edit_task()
    {
        auto doc = model::blank("actuator");
        Json pair{
            {"instance_name1", "a"}, {"instance_name2", "b"}, {"surface_name1", "top"}, {"surface_name2", "side"}};
        model::assign_reference(doc, pair, "instance_name1", "c", {});
        check(pair.at("surface_name1") == "" && pair.at("surface_name2") == "side",
              "Only clear the set owned by the changed instance");
        auto material = model::material("HomogeneousMaterial", "Ogden", false);
        material["mu"] = {1.2, 2.};
        const auto updated = model::change_material(material, "NeoHookean", false);
        check(updated.at("mu") == 1.2 && !updated.contains("alpha"), "Preserve the first modulus on a law change");
        const auto add = [&](const model::Path &parent, const std::string &family, const std::string &type)
        { return model::insert(doc, parent, model::new_child(doc, parent, family, type)); };
        const auto part = add(model::module(doc, "geometry"), "part", "BoundaryPart");
        const auto outer = add(part, "surface", "cpgeo_cylinder");
        const auto inner = add(part, "surface", "cpgeo_cylinder");
        check(doc.at(outer / "params" / "fix_end_caps") == true && doc.at(inner / "params" / "fix_end_caps") == false,
              "Only the first cylinder defaults to fixed end caps");

        const auto load = add(model::module(doc, "loads"), "fea_component", "Pressure");
        const auto target = load / "params" / "surface_name";
        doc.at(target) = "surface_1_All";
        const auto cases = model::module(doc, "steps") / "params" / "step_values";
        check(doc.at(cases / "load_case_1") == model::amplitudes(doc) && !doc.at(cases / "load_case_1").empty(),
              "New loads must populate existing cases");
        doc.at(cases)["another"] = model::amplitudes(doc);
        const auto groups = model::module(doc, "solver") / "params" / "task_step_list";
        doc.at(groups) = Json::array({Json::array({"another", "load_case_1"})});
        model::rename(doc, "step", "load_case_1", "drive");
        check(model::names(doc, "step") == std::vector<std::string>{"drive", "another"} &&
                  doc.at(groups / 0 / 1) == "drive",
              "Renaming must preserve registration and solver order");

        const auto updates = model::module(doc, "updater") / "params" / "geometry";
        doc.at(updates).push_back(model::updater(doc.at(part)));
        const auto matrix = updates / 0 / "constraints" / 1 / "params" / "min_distance";
        doc.at(matrix) = {{1, 2}, {3, 4}};
        model::rearrange(doc, part / "children", 1, 2);
        check(doc.at(matrix) == Json{{4, 3}, {2, 1}} && doc.at(target) == "surface_0_All",
              "Moving a surface must permute both distance axes and pressure references");
        model::rearrange(doc, part / "children", 1, -1);
        check(doc.at(matrix) == Json{{1}} && doc.at(target) == "", "Removing the loaded surface must clear the target");
        add(part, "surface", "cpgeo_cylinder");
        check(doc.at(target) == "", "A new surface must not inherit a deleted target");

        const auto offset = add(model::module(doc, "geometry"), "part", "OffsetBoundaryPart");
        add(offset, "surface", "bsp_cylinder");
        check(model::updater_targets(doc, false) == std::vector{offset}, "An updater target can only be bound once");
        auto &config = doc.at(updates / 0);
        model::retarget(doc, config, doc.at(offset / "name"));
        check(config.at("constraints").size() == 5 && doc.at(matrix).size() == 1, "Offset target constraints");
        model::retarget(doc, config, doc.at(part / "name"));
        check(config.at("constraints").size() == 3 && doc.at(matrix).size() == 2, "Ordinary target constraints");
    }

    void delete_cases()
    {
        std::string formula = "sin(sin) + 1.e-3 * e + sin";
        model::replace_variable(formula, "sin", "angle");
        model::replace_variable(formula, "e", "value");
        check(formula == "sin(angle) + 1.e-3 * value + angle", "Rename changed a function or an exponent");

        auto doc = model::blank("cases");
        const auto params = model::module(doc, "objective") / "params";
        const auto fn = params / "objective_function";
        const auto terms = params / "objective_terms";
        const auto steps = model::module(doc, "steps") / "params";
        const auto groups = model::module(doc, "solver") / "params" / "task_step_list";
        doc[steps / "step_values"]["second"] = Json::object();
        doc[steps / "step_values"]["third"] = Json::object();
        doc[steps / "generated_by"] = {{"second", "w"}, {"third", "w"}};
        doc[groups] = Json::array({Json::array({"load_case_1"}), Json::array({"second"})});
        doc[terms] = Json::array(
            {Json{{"id", "w"}, {"case_names", {"load_case_1", "second", "third"}}}, Json{{"step_name", "second"}}});
        doc[fn / "variables"]["x"] = {{"type", "python"}, {"steps", {"load_case_1", "second"}}};
        doc[fn / "expression"] = "x + term_0 + term_1";
        auto kept = doc;
        model::rename(kept, "step", "load_case_1", "");
        check(kept.at(groups) == Json::array({Json::array({"second"})}) && kept.at(terms / 0 / "case_names").empty() &&
                  kept.at(fn / "variables" / "x" / "steps") == Json::array({"second"}),
              "Case deletion must clear workspaces, filter selections and drop empty solver groups");

        auto plan = model::case_references(doc, terms / 0);
        check(plan.unused == std::vector<std::string>{"third"}, "Retain cases shared with other responses or groups");
        plan.apply(doc, true, true);
        check(doc.at(fn / "expression") == "x + term_0" && doc.at(steps / "generated_by").empty() &&
                  model::names(doc, "step") == std::vector<std::string>{"load_case_1", "second"},
              "Delete an objective, release owned cases and renumber remaining operands");
        doc[fn / "expression"] = "sqrt(x) * term_0";
        model::rename(doc, "variable", "x", "");
        check(doc.at(fn / "expression") == "sqrt(?) * term_0", "Flag missing operands in custom expressions");
    }

    void portable_task()
    {
        const auto root = fs::temp_directory_path() / ("morphopt-model-" + std::to_string(std::random_device{}()));
        check(fs::create_directory(root), "Create model test directory");
        std::ofstream(root / "source.inp") << "*Part, name=solid\n*Node, nset=N\n*Element, type=C3D4\n"
                                              "*Element, type=C3D6, elset=other\n*Surface, name=top\n*End Part\n";
        auto doc = model::blank("case");
        const auto geometry = model::module(doc, "geometry");
        const auto part = model::insert(doc, geometry, model::new_child(doc, geometry, "part", "INPPart"));
        auto &selection = doc.at(part / "params");
        selection["exterior_surface"] = "obsolete";
        model::assign_reference(doc, selection, "mesh_file", "source.inp", root);
        check(selection.at("inp_part_name") == "solid" && selection.at("exterior_surface") == "",
              "Selecting an INP file must select the only part and clear the former surface");
        const auto sets = model::part_sets(doc.at(part), Json::array(), 0, {}, root);
        check(sets.name == "solid" && sets.nodes == std::vector<std::string>{"N"} &&
                  sets.elements == std::vector<std::string>{"C3D4", "other"} &&
                  sets.surfaces == std::vector<std::string>{"top"},
              "INP part, element blocks and sets");

        const auto cases = model::module(doc, "steps") / "params" / "step_values";
        doc.at(cases)["another"] = Json::object();
        const auto variables = model::module(doc, "objective") / "params" / "objective_function" / "variables";
        doc[variables]["func"] = {{"type", "python"},
                                  {"source", "def f(states): return states['load_case_1']  # 'load_case_1'\n"}};
        check(model::case_references(doc, model::Path{}).retained.contains("load_case_1"), "Keep cases used in Python");
        model::rename(doc, "step", "load_case_1", "drive");
        const std::string code = "def f(states): return states[\"drive\"]  # 'load_case_1'\n";
        check(doc.at(variables / "func" / "source") == code, "Rename a reference without rewriting comments");
        const std::vector<std::string> order{"another", "drive"};
        const auto ordered = model::ordered_document(doc, model::serialize(doc), order);
        const auto saved = root / "saved" / "test.morph";
        model::save(ordered, root, saved);
        std::string source;
        auto task = model::read(saved, &source);
        check(model::step_order(source) == order, "Preserve explicit step order on disk");
        check(task.at(part / "params" / "mesh_file") == "morphopt_assets/source.inp", "Save portable mesh link");

        model::Bundle bundle;
        const auto nodes = model::prepare_task(task, saved.parent_path(), &bundle);
        const auto mesh = nodes.at("geometry").at("children").at(0).at("params").at("mesh_file").get<fs::path>();
        check(mesh.is_absolute() && fs::equivalent(mesh, saved.parent_path() / "morphopt_assets/source.inp"),
              "Resolve runtime mesh file");
        const auto result = root / "result";
        model::publish(bundle, result / model::restart_file);
        check(model::is_archive(result) && model::can_resume(result), "Detect restartable result");
        const auto archived = model::archived_task(result);
        const auto restart = model::read(archived);
        check(model::read_asset(archived.parent_path() / restart.at(variables / "func" / "file").get<fs::path>(),
                                "callback") == code,
              "Archive the exact Python source");
        check(fs::is_regular_file(archived.parent_path() / "morphopt_assets/source.inp"), "Archive the linked mesh");
        fs::remove_all(root);
    }

    void validation()
    {
        const Json limits{{"type", "int"}, {"minimum", 1}, {"maximum", 4}};
        check(model::valid_number(4, limits) && !model::valid_number(1.5, limits) && !model::valid_number(0, limits) &&
                  !model::valid_number("2", limits),
              "Catalog bounds and numeric types apply to both editors");
        check(!model::workspace_limit_issue(0, true).empty() && model::workspace_limit_issue(1, false).empty(),
              "Workspace limits must be positive");
        auto options = Json::parse(R"({"method":"shapeopt","layers":[{"pressure_channels":[2,1,2]}],
            "objectives":[{"pressures_kpa":{"1":60,"3":10}}]})");
        model::sync_pressures(options, false);
        check(options["objectives"][0]["pressures_kpa"] == Json{{"2", 0.}, {"1", 60.}},
              "Pressure channels preserve shared inputs and remove obsolete assignments");
        options["layers"][0]["pressure_channels"][1] = 1.5;
        try
        {
            model::sync_pressures(options, false);
            check(false, "Fractional pressure channel accepted");
        }
        catch (const std::invalid_argument &)
        {
        }

        auto doc = model::blank();
        const auto variable =
            model::module(doc, "objective") / "params" / "objective_function" / "variables" / "response";
        doc[variable] = {{"type", "python"},
                         {"steps", {"load_case_1"}},
                         {"source", "def evaluate(states): return 0"},
                         {"function", "invalid!"}};
        check(
            !model::available_name(doc, "variable", "Response") && !model::available_name(doc, "variable", "term_3") &&
                model::available_name(doc, "variable", "term_x") && !model::available_name(doc, "step", "LOAD_CASE_1"),
            "Names must be unique and avoid reserved operands");
        const auto errors = model::issues(doc, {}, false);
        check(std::ranges::any_of(
                  errors, [&](const auto &issue)
                  { return issue.path == variable && issue.message.find("function") != std::string::npos; }),
              "A callback diagnostic must point at the variable");
        doc[variable / "function"] = "evaluate";
        doc[variable / "source"] = "# def evaluate(state): pass\n\"\"\"\ndef evaluate(state): pass\n\"\"\"";
        const auto missing = model::issues(doc, {}, false);
        check(std::ranges::any_of(
                  missing, [&](const auto &issue)
                  { return issue.path == variable && issue.message.find("evaluate") != std::string::npos; }),
              "Text in comments or strings cannot define a callback");
        doc[variable / "source"] =
            "import math\r\n\r\ndef evaluate(\r\n    states: dict,\r\n) -> float:\r\n    return 0";
        check(std::ranges::none_of(model::issues(doc, {}, false),
                                   [&](const auto &issue) { return issue.path == variable; }),
              "A multiline Python signature must be recognized offline");
        const auto signature = model::python_signature(
            "def evaluate_extra(x): pass\n"
            "def evaluate(\n    states: dict[str, object], options=(1, 2),\n) -> float:\n    return 0",
            "evaluate");
        check(signature && signature->argument == "states" && signature->body_line == 4,
              "Offline signatures must retain the first argument across nested defaults");

        const auto loads = model::module(doc, "loads");
        auto add = [&](const std::string &type)
        { return model::insert(doc, loads, model::new_child(doc, loads, "fea_component", type)); };
        const auto point = add("ReferencePoint"), force = add("ConcentratedForce"), moment = add("ConcentratedMoment");
        const Json fields{{"step_name", "load_case_1"},
                          {"reference_point_name", doc.at(point / "name")},
                          {"force_load_name", doc.at(force / "name")},
                          {"moment_load_name", doc.at(moment / "name")}};
        const auto &snippets = model::catalog().at("snippets").at("items");
        const auto it =
            std::ranges::find_if(snippets, [](const Json &item) { return item.at("key") == "jacobian_6d_matrix"; });
        check(it != snippets.end(), "Jacobian template must be registered");
        const auto &snippet = *it;
        check(model::snippet_issue(doc, snippet, fields, false).empty(), "Consistent Jacobian template");
        doc[moment / "params" / "rp_name"] = "other";
        check(!model::snippet_issue(doc, snippet, fields, false).empty(), "Inconsistent Jacobian reference point");
    }

    void examples(const fs::path &directory)
    {
        int count = 0;
        for (const auto &entry : fs::directory_iterator(directory))
        {
            const auto &file = entry.path();
            if (file.extension() != ".morph")
            {
                continue;
            }
            const auto [task, notices] = model::import_document(model::read(file), false);
            check(notices.empty(), file.string() + " needed import recovery");
            for (const auto &error : model::issues(task, directory, false))
            {
                throw std::runtime_error(file.string() + " " + error.path.to_string() + " " + error.message);
            }
            ++count;
        }
        check(count > 0, "No example tasks found");
    }
}

int main(int argc, char **argv)
{
    check(argc == 2, "Expected the example directory");
    edit_task();
    delete_cases();
    portable_task();
    validation();
    examples(argv[1]);
}
