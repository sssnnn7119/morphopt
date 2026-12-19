"""Strategy selection must survive persistence and construct the selected policy."""

from pathlib import Path

import morphopt
import pytest
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.application.validation import DefinitionValidation
from morphopt.ui.model.configuration import (
    geometry_updater_config,
    materials_updater_config,
)
from morphopt.ui.model.fields import field_defaults
from morphopt.ui.model.strategies import strategy_config, strategy_specs
from morphopt.ui.widgets.updater_editor import UpdaterEditor, UpdaterStrategyEditor
from PySide6.QtWidgets import QApplication


@pytest.fixture(scope="module")
def app():
    return QApplication.instance() or QApplication([])


EXAMPLE = Path(__file__).resolve().parents[2] / "example/03_bending_actuator.morph"


def test_adaptive_defaults_apply_mild_early_relaxation():
    config = strategy_config("geometry", "AdaptiveShapeUpdate")
    assert config["params"]["initial_tolerance"] == 0.05
    assert config["params"]["final_tolerance"] == 0.0


@pytest.mark.parametrize("omit_strategy", [False, True])
def test_geometry_default_matches_the_form(app, omit_strategy):
    problem = ProblemLibrary.load(EXAMPLE)
    config = problem.updater.geometry[0]
    if omit_strategy:
        config.pop("update_strategy")
    selector = UpdaterStrategyEditor(config, "geometry", problem)
    assert selector.selector.currentData() == "AdaptiveShapeUpdate"
    assert ("update_strategy" in config) is not omit_strategy
    selector.close()


@pytest.mark.parametrize("group", ["geometry", "materials"])
def test_strategy_fields_match_default_config(group):
    for name, spec in strategy_specs(group).items():
        assert field_defaults(spec.fields) == strategy_config(group, name)["params"]


@pytest.mark.parametrize(
    "policy,parameter,setting",
    [
        ("AdaptiveShapeUpdate", "violation_tolerance", 0.02),
        ("AdaptiveShapeUpdate", "tightening_increment", 0.002),
        ("AdaptiveShapeUpdate", "weight_change_limit", 5.0),
        ("AdaptiveShapeUpdate", "max_solves", 4),
        ("AdaptiveShapeUpdate", "initial_tolerance", 0.3),
    ],
)
def test_shape_selection_parameters_round_trip_to_native_updater(
    app, tmp_path, policy, parameter, setting
):
    problem = ProblemLibrary.load(EXAMPLE)
    config = problem.updater.geometry[0]
    config["update_strategy"] = strategy_config("geometry", "FixedUpdate")
    editor = UpdaterEditor()
    editor.edit_node(problem.updater, problem)
    changes = []
    editor.changed.connect(changes.append)
    selector = editor.findChild(UpdaterStrategyEditor)
    previous_form = selector.parameters
    selector.selector.setCurrentIndex(selector.selector.findData(policy))
    assert previous_form.isHidden()
    assert config["update_strategy"] == strategy_config("geometry", policy)
    assert set(selector.parameters.controls) == set(config["update_strategy"]["params"])
    control = selector.parameters.controls[parameter]
    control.setText(str(setting))
    control.editingFinished.emit()
    assert config["update_strategy"]["params"][parameter] == setting
    assert len(changes) == 2
    loaded = ProblemLibrary.load(
        ProblemLibrary.save(problem, tmp_path / "strategy.morph")
    )
    assert loaded.updater.geometry[0]["update_strategy"] == config["update_strategy"]
    morphopt.check(tmp_path / "strategy.morph")
    editor.close()


def test_material_selector_excludes_shape_policy_and_generates_constant(app):
    problem = ProblemLibrary.load(EXAMPLE)
    config = materials_updater_config(constraints=())
    selector = UpdaterStrategyEditor(config, "materials", problem)
    assert [
        selector.selector.itemData(i) for i in range(selector.selector.count())
    ] == ["FixedUpdate"]
    value = selector.parameters.controls["value"]
    value.setText("2.5")
    value.editingFinished.emit()
    assert config["update_strategy"]["params"]["value"] == 2.5
    selector.close()


def test_default_configs_have_independent_strategy_parameters():
    assert list(strategy_specs("geometry")) == [
        "FixedUpdate",
        "SensitivityShapeUpdate",
        "AdaptiveShapeUpdate",
    ]
    first, second = geometry_updater_config(), geometry_updater_config()
    first["update_strategy"]["params"]["initial_tolerance"] = 0.3
    assert second["update_strategy"] == strategy_config(
        "geometry", "AdaptiveShapeUpdate"
    )


def test_adaptive_cross_field_validation_marks_the_optimizer():
    problem = ProblemLibrary.load(EXAMPLE)
    config = problem.updater.geometry[0]
    policy = strategy_config("geometry", "AdaptiveShapeUpdate")
    config["update_strategy"] = policy
    validation = DefinitionValidation(problem)
    validation.updaters()
    assert id(config) not in validation.errors
    policy["params"]["final_tolerance"] = 0.3
    validation = DefinitionValidation(problem)
    validation.updaters()
    assert "final_tolerance" in " ".join(validation.errors[id(config)])


def test_selecting_policies_and_opening_existing_config_do_not_insert_defaults(app):
    problem = ProblemLibrary.load(EXAMPLE)
    config = problem.updater.geometry[0]
    config.pop("update_strategy", None)
    selector = UpdaterStrategyEditor(config, "geometry", problem)
    assert "update_strategy" not in config
    selector.selector.setCurrentIndex(selector.selector.findData("AdaptiveShapeUpdate"))
    selector.selector.setCurrentIndex(selector.selector.findData("FixedUpdate"))
    assert config["update_strategy"] == strategy_config("geometry", "FixedUpdate")
    assert set(selector.parameters.controls) == {"value"}
    selector.close()


def test_pointwise_sensitivity_strategy_round_trips_through_ui_and_cli(app, tmp_path):
    problem = ProblemLibrary.load(EXAMPLE)
    config = problem.updater.geometry[0]
    selector = UpdaterStrategyEditor(config, "geometry", problem)
    selector.selector.setCurrentIndex(
        selector.selector.findData("SensitivityShapeUpdate")
    )
    assert config["update_strategy"] == {"type": "SensitivityShapeUpdate", "params": {}}
    loaded = ProblemLibrary.load(
        ProblemLibrary.save(problem, tmp_path / "pointwise.morph")
    )
    assert loaded.updater.geometry[0]["update_strategy"] == config["update_strategy"]
    morphopt.check(tmp_path / "pointwise.morph")
    selector.close()
