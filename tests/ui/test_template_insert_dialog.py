"""TorchFEA template parameters and insertion into inline Python variables."""

from pathlib import Path

import morphopt
import pytest
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.application.fields import SnippetInputs
from morphopt.ui.codegen.snippets import shared_fea_snippets
from morphopt.ui.i18n import tr
from morphopt.ui.model.node_types.loads import (
    ConcentratedForceNode,
    ConcentratedMomentNode,
)
from morphopt.ui.model.node_types.parts import (
    BoundaryPartNode,
    BoxPartNode,
    OffsetBoundaryPartNode,
)
from morphopt.ui.widgets.codeeditor import CodeEditor
from morphopt.ui.widgets.objective_editor import JacobianLoadSelector, VariableEditor
from morphopt.ui.widgets.template_insert_dialog import TemplateInsertDialog
from PySide6.QtWidgets import QApplication, QComboBox, QMessageBox, QPushButton


@pytest.fixture(scope="module")
def app():
    return QApplication.instance() or QApplication([])


@pytest.fixture
def problem():
    definition = ProblemLibrary.create_blank()
    for part in (
        OffsetBoundaryPartNode(name="offset"),
        OffsetBoundaryPartNode(name="other_offset"),
        BoundaryPartNode(name="boundary"),
        BoxPartNode(name="box"),
    ):
        definition.add_part(part)
    return definition


@pytest.mark.parametrize(
    "instance,elements",
    [
        ("", []),
        ("missing", []),
        ("offset-1", ["C3D4", "C3D6"]),
        ("boundary-1", ["C3D4"]),
        ("box-1", ["C3D8"]),
    ],
)
def test_snippet_element_catalog_is_scoped_to_its_instance(problem, instance, elements):
    assert SnippetInputs(problem).values("elements", instance_name=instance) == elements


@pytest.mark.parametrize(
    "key", ["gaussian_energy_density", "gaussian_deformation_gradient"]
)
def test_element_selector_follows_instance_and_preserves_only_valid_selections(
    app, problem, key
):
    snippet = next(item for item in shared_fea_snippets() if item.key == key)
    dialog = TemplateInsertDialog(snippet, problem)
    instances = dialog._fields["instance_name"]
    elements = dialog._fields["element_name"]

    def names():
        return [elements.itemData(index) for index in range(elements.count())]

    try:
        assert names() == [""]
        instances.setCurrentIndex(instances.findData("offset-1"))
        assert names() == ["", "C3D4", "C3D6"]
        elements.setCurrentIndex(elements.findData("C3D6"))
        instances.setCurrentIndex(instances.findData("other_offset-1"))
        assert dialog.parameter_values()["element_name"] == "C3D6"
        assert "element_name = 'C3D6'" in snippet.render(dialog.parameter_values())

        instances.setCurrentIndex(instances.findData("boundary-1"))
        assert names() == ["", "C3D4"]
        assert dialog.parameter_values()["element_name"] == ""
        elements.setCurrentIndex(elements.findData("C3D4"))
        instances.setCurrentIndex(instances.findData("offset-1"))
        assert dialog.parameter_values()["element_name"] == "C3D4"

        instances.setCurrentIndex(instances.findData("box-1"))
        assert names() == ["", "C3D8"]
        assert dialog.parameter_values()["element_name"] == ""
        instances.setEditText("missing")
        assert names() == [""]
    finally:
        dialog.close()
        app.processEvents()


@pytest.fixture
def bending():
    path = Path(__file__).resolve().parents[2] / "example/03_bending_actuator.morph"
    problem = ProblemLibrary.load(path)
    for cls, name in (
        (ConcentratedForceNode, "force"),
        (ConcentratedMomentNode, "moment"),
    ):
        load = problem.add_component(cls(name=name, rp_name="RP_1"))
        for values in problem.steps.step_values.values():
            values[load] = [0.0] * 3
    problem.objective.objective_function = {"variables": {}, "expression": ""}
    return problem


def choose_parameters(dialog):
    values = {
        "step_name": "load_case_2",
        "instance_name": "actuator-1",
        "reference_point_name": "RP_1",
        "element_name": "C3D4",
        "force_load_name": "force",
        "moment_load_name": "moment",
    }
    for key, combo in dialog._fields.items():
        if key in values:
            index = combo.findData(values[key])
            assert index >= 0
            combo.setCurrentIndex(index)
    dialog._accept()
    return dialog.result()


def test_insert_all_templates_as_scalar_variables(app, bending, monkeypatch, tmp_path):
    monkeypatch.setattr(TemplateInsertDialog, "exec", choose_parameters)
    monkeypatch.setattr(QMessageBox, "warning", lambda *args: pytest.fail(args[-1]))
    editor = VariableEditor()
    editor.set_problem(bending)
    function = bending.objective.objective_function
    for i, snippet in enumerate(shared_fea_snippets()):
        editor._add("python")
        variable = function["variables"][f"v{i + 1}"]
        card = editor._cards.itemAt(i).widget()
        picker = card.findChild(QComboBox)
        picker.setCurrentIndex(i)
        assert picker.currentText() == tr(snippet.name_key)
        button = next(
            button
            for button in card.findChildren(QPushButton)
            if button.text() == tr("ui.widgets.objective_editor.insert_snippet")
        )
        button.click()
        source = variable["source"]
        assert "states['load_case_2']" in source
        assert "self." not in source
        assert f"return {snippet.result}" in source
        compile(source, snippet.key, "exec")
        cases, loads = card.findChildren(JacobianLoadSelector)
        assert (
            cases.selected_names()
            == variable["steps"]
            == ["load_case_1", "load_case_2"]
        )
        if snippet.key.startswith("jacobian_"):
            assert variable["loads"] == [
                [name, i] for name in ("force", "moment") for i in range(3)
            ]
            assert loads.selected_names() == [
                f"{name}[{i}]" for name, i in variable["loads"]
            ]
        else:
            assert not loads.selected_names()
    path = ProblemLibrary.save(bending, tmp_path / "templates.morph")
    morphopt.check(path)
    assert ProblemLibrary.load(path).objective.objective_function == function
    editor.close()


def test_insert_into_custom_callback_preserves_return_and_loads(
    app, bending, monkeypatch
):
    monkeypatch.setattr(TemplateInsertDialog, "exec", choose_parameters)
    monkeypatch.setattr(QMessageBox, "warning", lambda *args: pytest.fail(args[-1]))
    editor = VariableEditor()
    editor.set_problem(bending)
    editor._add("python")
    card = editor._cards.itemAt(0).widget()
    source = card.findChild(CodeEditor)
    cases, loads = card.findChildren(JacobianLoadSelector)
    loads._checks["pressure_1[0]"].setChecked(True)
    variable = bending.objective.objective_function["variables"]["v1"]
    original = "def evaluate(results):\n    coefficient = 0.5\n    return (\n        coefficient * jacobian_6d_norm\n    )\n"
    source.set_body(original)
    source.edit.setTextCursor(source.edit.document().find("coefficient *"))
    snippet = next(
        item for item in shared_fea_snippets() if item.key == "jacobian_6d_response"
    )
    editor._insert_template(snippet, variable, source, cases, loads)
    assert source.body().startswith(
        "def evaluate(results):\n    coefficient = 0.5\n    step_state = results['load_case_2']"
    )
    assert source.body().endswith(
        "    return (\n        coefficient * jacobian_6d_norm\n    )\n"
    )
    assert len(variable["loads"]) == 7 and ["pressure_1", 0] in variable["loads"]
    assert source.body() == variable["source"]
    compile(source.body(), "evaluate", "exec")
    source.edit.undo()
    assert source.body() == original
    editor.close()


def test_invalid_callback_preserves_source_and_selection(app, bending, monkeypatch):
    monkeypatch.setattr(TemplateInsertDialog, "exec", choose_parameters)
    warnings = []
    monkeypatch.setattr(QMessageBox, "warning", lambda *args: warnings.append(args[-1]))
    editor = VariableEditor()
    editor.set_problem(bending)
    editor._add("python")
    card = editor._cards.itemAt(0).widget()
    source = card.findChild(CodeEditor)
    cases, loads = card.findChildren(JacobianLoadSelector)
    variable = bending.objective.objective_function["variables"]["v1"]
    source.set_body("def evaluate(results):\n    return (")
    snippet = next(
        item for item in shared_fea_snippets() if item.key == "jacobian_6d_matrix"
    )
    editor._insert_template(snippet, variable, source, cases, loads)
    assert warnings == [tr("ui.widgets.objective_editor.template_callback")]
    assert variable["source"] == source.body() == "def evaluate(results):\n    return ("
    assert variable["loads"] == loads.selected_names() == []
    assert variable["steps"] == cases.selected_names() == ["load_case_1"]
    source.set_body("")
    variable["function"] = "response"
    editor._insert_template(snippet, variable, source, cases, loads)
    assert "def response(states:" in variable["source"]
    compile(source.body(), "response", "exec")
    editor.close()
