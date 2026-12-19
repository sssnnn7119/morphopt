"""End-to-end checks for the editor's displacement and script responses."""

from pathlib import Path

import morphopt
import pytest
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.application.completion import completion_items
from morphopt.ui.application.load_cases import case_objectives, remove_case, rename_case
from morphopt.ui.application.validation import DefinitionValidation
from morphopt.ui.widgets.codeeditor import CodeEditor
from morphopt.ui.widgets.objective_editor import JacobianLoadSelector, ObjectiveEditor
from PySide6.QtWidgets import QApplication, QLineEdit, QMessageBox

EXAMPLES = Path(__file__).resolve().parents[2] / "example"


@pytest.fixture(scope="module")
def app():
    return QApplication.instance() or QApplication([])


@pytest.mark.parametrize("suffix", ["", "_python"])
def test_expression_roundtrip_with_renamed_variable(app, suffix, tmp_path):
    problem = ProblemLibrary.load(EXAMPLES / f"03_bending_actuator{suffix}.morph")
    editor = ObjectiveEditor()
    editor.set_problem(problem)
    assert editor.mode.currentIndex() == 1
    expected = "objective" if suffix else "-positive_ry + negative_ry"
    assert editor.variables.expression.text() == expected
    card = editor.variables._cards.itemAt(0).widget()
    name = card.findChild(QLineEdit)
    name.setText("positive")
    name.editingFinished.emit()
    function = problem.objective.objective_function
    assert function["expression"] == (
        "positive" if suffix else "-positive + negative_ry"
    )
    assert list(function["variables"]) == (
        ["positive"] if suffix else ["positive", "negative_ry"]
    )
    path = ProblemLibrary.save(problem, tmp_path / "renamed.morph")
    assert ProblemLibrary.load(path).objective.objective_function == function
    assert not DefinitionValidation(problem).collect()
    morphopt.check(path)
    editor.close()


def test_python_file_to_inline_with_jacobian_and_case_rename(app, tmp_path):
    problem = ProblemLibrary.load(EXAMPLES / "03_bending_actuator_python.morph")
    function = problem.objective.objective_function
    variable = function["variables"]["objective"]
    # Keep an independent term when the Python variable is removed with its case.
    function["variables"]["negative_ry"] = {
        "type": "displacement",
        "step": "load_case_2",
        "reference_point": "RP_1",
        "component": "ry",
    }
    function["expression"] = "objective + negative_ry"
    editor = ObjectiveEditor()
    editor.set_problem(problem)
    editor.variables._embed_script(variable)
    assert "file" not in variable
    card = editor.variables._cards.itemAt(0).widget()
    source = card.findChild(CodeEditor)
    assert "def objective" in source.body()
    source.set_body(
        "raise AssertionError('must not run during check')\n" + source.body()
    )
    cases, loads = card.findChildren(JacobianLoadSelector)
    loads._checks["pressure_1[0]"].setChecked(True)
    cases._checks["load_case_2"].setChecked(False)
    assert variable["steps"] == ["load_case_1"]
    cases._checks["load_case_2"].setChecked(True)
    assert variable["loads"] == [["pressure_1", 0]]
    assert variable["steps"] == ["load_case_1", "load_case_2"]
    assert case_objectives(problem, "load_case_1") == [variable]
    rename_case(problem, "load_case_1", "positive")
    assert variable["steps"] == ["positive", "load_case_2"]
    assert "states['positive']" in variable["source"]
    assert not DefinitionValidation(problem).collect()
    path = ProblemLibrary.save(problem, tmp_path / "embedded.morph")
    morphopt.check(path)
    assert ProblemLibrary.load(path).objective.objective_function == function
    remove_case(problem, "positive", remove_terms=True, remove_unused=False)
    assert function["expression"] == "negative_ry"
    assert list(function["variables"]) == ["negative_ry"]
    editor.close()


def test_script_editor_and_mode_switch(app, monkeypatch, tmp_path):
    problem = ProblemLibrary.load(EXAMPLES / "03_bending_actuator.morph")
    editor = ObjectiveEditor()
    editor.set_problem(problem)
    monkeypatch.setattr(
        QMessageBox, "question", lambda *_: QMessageBox.StandardButton.No
    )
    editor.mode.setCurrentIndex(0)
    assert editor.mode.currentIndex() == 1
    assert problem.objective.objective_function is not None
    monkeypatch.setattr(
        QMessageBox, "question", lambda *_: QMessageBox.StandardButton.Yes
    )
    editor.mode.setCurrentIndex(0)
    assert problem.objective.objective_function is None
    editor._add_term("displacement")
    assert len(problem.objective.objective_terms) == 1
    editor.mode.setCurrentIndex(1)
    editor.variables._add("python")
    editor.variables._add("displacement")
    assert editor.variables.expression.text() == "v1 + v2"
    assert not DefinitionValidation(problem).collect()
    morphopt.check(ProblemLibrary.save(problem, tmp_path / "combined.morph"))
    labels = [i.label for i in completion_items("_objective_function", problem)]
    assert "states['load_case_1'].gc" in labels
    assert "state.jacobian['pressure_1']" in labels
    assert not any(label.startswith("self.") for label in labels)
    editor.close()


@pytest.mark.parametrize(
    "bad",
    [
        {"steps": ["missing"]},
        {"loads": [["pressure_1", 1]]},
        {"steps": []},
        {"function": "unknown"},
        {"source": "def objective(states):\n    ("},
    ],
)
def test_invalid_callback_is_highlighted(bad):
    problem = ProblemLibrary.load(EXAMPLES / "03_bending_actuator_python.morph")
    variable = problem.objective.objective_function["variables"]["objective"]
    variable["source"] = Path(variable.pop("file")).read_text()
    variable.update(bad)
    assert id(problem.objective) in DefinitionValidation(problem).collect()
