"""Current model format is explicit and does not migrate retired fields."""

import json
from pathlib import Path
from unittest.mock import patch

import morphopt
import pytest
from morphopt.constants import CONSTANT
from morphopt.ui.application import ProblemLibrary, ProblemSession
from morphopt.ui.application.validation import DefinitionValidation
from morphopt.ui.model.node_types.parts import INPPartNode
from morphopt.ui.model.problem import Node, ProblemDefinition
from morphopt.ui.model.strategies import strategy_config


def test_unknown_node_kind_is_rejected():
    with pytest.raises(ValueError, match="Unknown model node kind"):
        Node.from_dict({"kind": "old_geometry"})


def test_unknown_node_fields_are_rejected():
    with pytest.raises(ValueError, match="Unknown fields"):
        Node.from_dict(
            {"kind": "part", "params": {"type": "CADPart", "retired_field": 2}}
        )


def test_retired_updater_code_is_rejected():
    with pytest.raises(ValueError, match="Raw updater code"):
        Node.from_dict({"kind": "updater", "params": {"materials": [{"code": "pass"}]}})


def test_native_definition_stores_only_task_and_wizard_data():
    data = ProblemLibrary.create("shapeopt").to_dict()
    assert set(data) == {"label", "result_folder", "root", "quickstart"}
    assert ProblemDefinition.from_dict(data).to_dict() == data
    data.pop("quickstart")
    assert ProblemDefinition.from_dict(data).to_dict() == data


def test_assets_on_another_drive_can_still_be_saved(tmp_path):
    asset = tmp_path / "网格.inp"
    asset.touch()
    problem = ProblemLibrary.create_blank()
    problem.add_part(
        INPPartNode(name="part", mesh_file=str(asset), inp_part_name="body")
    )
    path = tmp_path / "task.morph"
    ProblemLibrary.save(problem, path)
    assert '"mesh_file": "网格.inp"' in path.read_text(encoding="utf-8")

    with patch("os.path.relpath", side_effect=ValueError("different drives")):
        ProblemLibrary.save(problem, path)
    assert asset.as_posix() in path.read_text(encoding="utf-8")
    assert Path(ProblemLibrary.load(path).parts()[0].mesh_file) == asset.resolve()


def test_numeric_text_remains_text_in_generated_source():
    problem = ProblemLibrary.create("shapeopt")
    problem.label = "123"
    assert json.loads(ProblemSession(problem).source())["label"] == "123"


def test_unknown_updater_item_is_not_silently_dropped():
    problem = ProblemLibrary.create("shapeopt")
    unknown = {"type": "RetiredConstraint"}
    problem.updater.geometry[0]["constraints"].append(unknown)
    assert id(unknown) in DefinitionValidation(problem).collect()


def load_definition_file(tmp_path, data):
    path = tmp_path / "definition.morph"
    path.write_text(json.dumps(data), encoding="utf-8")
    issues = []
    return ProblemLibrary.load(path, issues=issues), issues


@pytest.mark.parametrize("stored", [[], [[1.75]]])
def test_import_and_export_fill_missing_surface_distances(tmp_path, stored):
    data = ProblemLibrary.create("shapeopt").to_dict()
    updater = next(
        node for node in data["root"]["children"] if node["kind"] == "updater"
    )
    config = updater["params"]["geometry"][0]
    config["constraints"] = [{"type": "Distance", "params": {"min_distance": stored}}]

    problem, _ = load_definition_file(tmp_path, data)
    count = len(problem.surfaces())
    default = CONSTANT.UI.UPDATER_EDITOR.DEFAULT_INTER_SURFACE_DISTANCE
    expected = [[default] * count for _ in range(count)]
    if stored:
        expected[0][0] = stored[0][0]
    term = problem.updater.geometry[0]["constraints"][0]
    assert term["params"]["min_distance"] == expected
    path = ProblemLibrary.save(problem, tmp_path / "task.morph")
    saved = ProblemLibrary.load(path)
    assert (
        saved.updater.geometry[0]["constraints"][0]["params"]["min_distance"]
        == expected
    )


@pytest.mark.parametrize("item_type", ["BspRelation", "CPGEORelation"])
def test_file_import_preserves_related_surface_index(tmp_path, item_type):
    data = ProblemLibrary.create("shapeopt").to_dict()
    updater = next(
        node for node in data["root"]["children"] if node["kind"] == "updater"
    )
    relation = {
        "type": item_type,
        "surface_index": 1,
        "related_surface_index": 0,
        "params": {"pose": [0.0, 0.0, 0.0, 0.0, 0.0, 2.0943951023931953]},
    }
    updater["params"]["geometry"][0]["symmetry_constraints"] = [relation]
    problem, issues = load_definition_file(tmp_path, data)
    assert problem.updater.geometry[0]["symmetry_constraints"] == [relation]
    assert not issues
    saved = ProblemLibrary.save(problem, tmp_path / "roundtrip.morph")
    assert ProblemLibrary.load(saved, issues=[]).updater.geometry[0][
        "symmetry_constraints"
    ] == [relation]


def test_file_import_defaults_missing_fields_and_ignores_unknown_content(tmp_path):
    data = ProblemLibrary.create("shapeopt").to_dict()
    data["future_setting"] = {"anything": 123}
    del data["result_folder"]
    geometry = next(
        node for node in data["root"]["children"] if node["kind"] == "geometry"
    )
    part = geometry["children"][0]
    part["params"]["fea_seed_size"] = 2.75
    part["params"]["retired_field"] = True
    geometry["children"].append({"kind": "future_geometry", "name": "unsupported"})
    geometry["children"].append({"kind": "part", "params": {"type": "FuturePart"}})
    problem, issues = load_definition_file(tmp_path, data)
    assert problem.parts()[0].fea_seed_size == 2.75
    assert len(problem.parts()) == 1
    assert {
        "ui.import.default_fields",
        "ui.import.ignored_fields",
        "ui.import.skipped",
    } <= {issue.key for issue in issues}
    saved = ProblemLibrary.save(problem, tmp_path / "normalized.morph")
    restored_issues = []
    restored = ProblemLibrary.load(saved, issues=restored_issues)
    assert not restored_issues
    assert restored.to_dict() == problem.to_dict()


def test_file_import_projects_nested_updater_terms_and_strategy_parameters(tmp_path):
    data = ProblemLibrary.create("shapeopt").to_dict()
    updater = next(
        node for node in data["root"]["children"] if node["kind"] == "updater"
    )
    config = updater["params"]["geometry"][0]
    config["code"] = "retired raw updater body"
    config["constraints"] = [
        {"type": "Fairness", "params": {"retired_parameter": 100}},
        {"type": "FuturePenalty", "params": {"x": 10}},
    ]
    config["update_strategy"] = {
        "type": "AdaptiveShapeUpdate",
        "params": {"initial_tolerance": 0.1, "old_schedule": 50},
        "unsupported_option": True,
    }
    del config["max_step_length"]
    problem, issues = load_definition_file(tmp_path, data)
    restored = problem.updater.geometry[0]
    assert "code" not in restored
    curvature_limit = CONSTANT.KERNEL.SHAPE_CONSTRAINTS.FAIRNESS.CURVATURE_LIMIT
    assert restored["constraints"] == [
        {"type": "Fairness", "params": {"max_curvature": curvature_limit}}
    ]
    policy = restored["update_strategy"]
    assert policy["params"]["initial_tolerance"] == 0.1
    assert policy["params"]["violation_tolerance"] == 0.1
    assert "old_schedule" not in policy["params"]
    assert restored["max_step_length"] > 0
    assert issues


def test_file_import_uses_default_policy_for_an_unknown_strategy(tmp_path):
    data = ProblemLibrary.create("shapeopt").to_dict()
    updater = next(
        node for node in data["root"]["children"] if node["kind"] == "updater"
    )
    updater["params"]["geometry"][0]["update_strategy"] = {"type": "FutureStrategy"}
    problem, issues = load_definition_file(tmp_path, data)
    assert problem.updater.geometry[0]["update_strategy"] == strategy_config(
        "geometry",
    )
    assert any("FutureStrategy" in str(issue) for issue in issues)


def test_file_import_restores_missing_sections_and_keeps_first_duplicate(tmp_path):
    data = ProblemLibrary.create_blank(label="partial").to_dict()
    data["root"]["children"] = [
        {"kind": "geometry", "name": "first", "params": {}, "children": []},
        {"kind": "geometry", "name": "second", "params": {}, "children": []},
    ]
    problem, issues = load_definition_file(tmp_path, data)
    assert problem.geometry.name == "first"
    assert problem.solver.task_step_list == []
    assert set(problem.steps.step_values) == {"load_case_1"}
    assert issues


def test_file_import_filters_objective_terms_and_supplies_term_defaults(tmp_path):
    data = ProblemLibrary.create("shapeopt").to_dict()
    objective = next(
        node for node in data["root"]["children"] if node["kind"] == "objective"
    )
    objective["params"]["objective_terms"] = [
        {
            "type": "displacement",
            "reference_point_name": "RP_1",
            "component": "ry",
            "step_name": "load_case_1",
            "future_option": 9,
        },
        {"type": "FutureObjective"},
    ]
    problem, issues = load_definition_file(tmp_path, data)
    assert len(problem.objective.objective_terms) == 1
    term = problem.objective.objective_terms[0]
    assert term["weight"] == 1.0
    assert term["direction"] == "target"
    assert "future_option" not in term
    assert issues


@pytest.mark.parametrize(
    "example", sorted((Path(__file__).resolve().parents[2] / "example").glob("*.morph"))
)
def test_native_examples_open_in_ui_and_check_after_save(example, tmp_path):
    issues = []
    problem = ProblemLibrary.load(example, issues=issues)
    assert not issues
    assert not DefinitionValidation(problem).collect()
    document = json.loads(ProblemSession(problem).source())
    assert document == problem.to_dict()
    saved = ProblemLibrary.save(problem, tmp_path / example.name)
    restored = ProblemLibrary.load(saved)
    assert restored.to_dict() == document
    morphopt.check(saved)


def test_unreadable_json_is_still_an_import_error(tmp_path):
    path = tmp_path / "broken.morph"
    path.write_text("{invalid json")
    with pytest.raises(json.JSONDecodeError):
        ProblemLibrary.load(path)


def test_file_import_skips_unreadable_entries_without_losing_known_nodes(tmp_path):
    data = ProblemLibrary.create("shapeopt").to_dict()
    data["root"]["children"].append(42)
    geometry = next(
        node
        for node in data["root"]["children"]
        if isinstance(node, dict) and node["kind"] == "geometry"
    )
    geometry["children"].extend(
        [None, {"kind": "part", "params": {"type": ["invalid"]}}]
    )
    problem, issues = load_definition_file(tmp_path, data)
    assert len(problem.parts()) == 1
    assert any(issue.key == "ui.import.skipped" for issue in issues)


def test_file_import_defaults_a_missing_objective_type(tmp_path):
    data = ProblemLibrary.create_blank().to_dict()
    objective = next(
        node for node in data["root"]["children"] if node["kind"] == "objective"
    )
    objective["params"]["objective_terms"] = [
        {"reference_point_name": "tip", "component": "ux"}
    ]
    problem, issues = load_definition_file(tmp_path, data)
    term = problem.objective.objective_terms[0]
    assert term["type"] == "displacement"
    assert term["weight"] == 1.0
    assert issues
