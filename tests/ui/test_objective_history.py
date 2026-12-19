"""Native objective contributions and independently selected history curves."""

import csv
import json

import numpy as np
import pytest
from morphopt.postprocess.history import History
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.i18n import tr
from morphopt.ui.model.configuration import metric_term_config, objective_term_config
from morphopt.ui.presentation.labels import node_title
from morphopt.ui.presentation.navigation import ObjectiveItemTreeNode
from morphopt.ui.widgets.objective_editor import ObjectiveEditor
from morphopt.ui.widgets.observation_pages import MetricsPage
from PySide6.QtCore import Qt
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QApplication, QDoubleSpinBox, QSpinBox


@pytest.mark.parametrize(
    "kind,key,text",
    [
        ("displacement", "target", "-12.75"),
        ("displacement", "weight", "12.75"),
        ("workspace", "normalization", "12.75"),
        ("workspace", "gauss_order", "4"),
    ],
)
def test_numeric_objective_edits_commit_once_after_complete_input(kind, key, text):
    app = QApplication.instance() or QApplication([])
    problem = ProblemLibrary.create("shapeopt")
    term = objective_term_config(kind)
    problem.objective.objective_terms = [term]
    editor = ObjectiveEditor()
    editor.set_problem(problem)
    editor.show()
    editor.activateWindow()
    assert QTest.qWaitForWindowActive(editor)
    app.processEvents()
    fields = editor._term_fields[0]
    if kind == "workspace":
        numeric_type = QSpinBox if key == "gauss_order" else QDoubleSpinBox
        control = fields["workspace"].findChild(numeric_type)
    else:
        control = fields[key]
    changes = []
    editor.changed.connect(changes.append)
    original = term[key]
    try:
        edit = control.lineEdit()
        edit.setFocus()
        edit.selectAll()
        QTest.keyClicks(edit, text)
        assert term[key] == original
        assert changes == []
        QTest.keyClick(edit, Qt.Key.Key_Tab)
        app.processEvents()
        assert term[key] == float(text)
        assert changes == [problem.objective]
    finally:
        editor.close()


def test_history_reads_weighted_contributions_from_native_run(design_archive):
    history = design_archive.load_history()
    assert len(history.records) == 2
    for row in history.records:
        assert list(row["metrics"]) == ["objective_0", "objective_1"]
        assert sum(row["metrics"].values()) == pytest.approx(row["objective"])
        assert "constraint_weights" in row["optimizers"]["actuator"]
    assert design_archive.load_history(1).records == history.records[:1]


def test_objective_and_metric_tree_and_card_indices_start_at_zero():
    _app = QApplication.instance() or QApplication([])
    problem = ProblemLibrary.create_blank()
    problem.objective.objective_terms = [objective_term_config("displacement")]
    problem.objective.metrics_terms = [metric_term_config("displacement")]
    for category, terms in (
        ("objective", problem.objective.objective_terms),
        ("metric", problem.objective.metrics_terms),
    ):
        handle = ObjectiveItemTreeNode(problem.objective, category, 0, terms[0])
        label = node_title(problem, handle)
        assert " 0 " in label
    editor = ObjectiveEditor()
    editor.set_problem(problem)
    assert editor._term_cards[0].title().startswith("0.")
    assert editor._metric_cards[0].title().startswith("0.")
    editor.close()


def history(metrics):
    values = np.asarray(metrics, dtype=float)
    result = History()
    for index, objective in enumerate([4.0, 2.0]):
        record = {"objective": objective}
        if index < len(values):
            record["metrics"] = {
                str(column): value for column, value in enumerate(values[index])
            }
        result.records.append(record)
    return result


def test_curve_selection_is_independent_and_survives_refresh_and_theme():
    _app = QApplication.instance() or QApplication([])
    page = MetricsPage()
    data = history([[10.0, -3.0], [20.0, -7.0]])
    page.update_from_history(data, 2)
    assert page.curve_selector.count() == 3
    assert page.curve_selector.itemText(1) == tr(
        "ui.widgets.observation_pages.metric_value", value_0=0
    )
    np.testing.assert_equal(page.figure.axes[0].lines[0].get_ydata(), [4.0, 2.0])
    page.curve_selector.setCurrentIndex(2)
    axes = page.figure.axes[0]
    assert len(axes.lines) == 1
    np.testing.assert_equal(axes.lines[0].get_ydata(), [-3.0, -7.0])
    page.update_from_history(data, 1)
    page.apply_theme()
    page.apply_language()
    page._font_changed("chart")
    assert page.curve_selector.currentIndex() == 2
    np.testing.assert_equal(page.figure.axes[0].lines[0].get_ydata(), [-3.0, -7.0])
    page.clear()
    assert page.curve_selector.count() == 0
    assert not page.curve_selector.isEnabled()
    page.update_from_history(history([[0.0], [1.0]]), 2)
    assert page.curve_selector.currentIndex() == 0
    page.close()


def test_missing_metric_rows_leave_gaps_in_the_curve():
    _app = QApplication.instance() or QApplication([])
    page = MetricsPage()
    page.update_from_history(history([[10.0]]), 2)
    page.curve_selector.setCurrentIndex(1)
    values = page.figure.axes[0].lines[0].get_ydata()
    assert values[0] == 10.0 and np.isnan(values[1])
    page.close()


def test_named_metric_editor_serializes_and_native_dictionary_names_reach_plot(
    tmp_path,
):
    _app = QApplication.instance() or QApplication([])
    problem = ProblemLibrary.create_blank()
    problem.objective.objective_terms = [objective_term_config("displacement")]
    problem.objective.metrics_terms = [metric_term_config("displacement")]
    editor = ObjectiveEditor()
    editor.set_problem(problem)
    field = editor._metric_fields[0]["name"]
    field.setText("tip_displacement")
    field.editingFinished.emit()
    ProblemLibrary.save(problem, tmp_path / "named.morph")
    loaded = ProblemLibrary.load(tmp_path / "named.morph")
    assert loaded.objective.metrics_terms[0]["name"] == "tip_displacement"
    metrics = {"tip_displacement": 2.0, "Ry": 3.0, "伸长量": 5.0, "objective_0": 4.0}
    with (tmp_path / "history_record.csv").open(
        "w", newline="", encoding="utf-8"
    ) as stream:
        writer = csv.writer(stream)
        writer.writerow(["iteration", "objective", "metrics"])
        writer.writerow([1, 4.0, json.dumps(metrics, ensure_ascii=False)])
    restored = History.read(tmp_path)
    page = MetricsPage()
    page.update_from_history(restored, 1)
    for index, name in enumerate(metrics):
        label = tr("ui.widgets.observation_pages.metric_value", value_0=name)
        assert page.table.horizontalHeaderItem(index + 2).text() == label
        assert page.curve_selector.itemText(index + 1) == label
    page.curve_selector.setCurrentIndex(3)
    np.testing.assert_equal(page.figure.axes[0].lines[0].get_ydata(), [5.0])
    editor.close()
    page.close()


def test_custom_history_fields_appear_without_registering_columns():
    _app = QApplication.instance() or QApplication([])
    data = History()
    data.records.append(
        dict(
            objective=4.0,
            diagnostics={"residual": 0.1},
            vector=[[1.0, 2.0]],
            status="running",
        )
    )
    data.records.append(
        dict(
            objective=2.0,
            diagnostics={"new_value": 3.0},
            vector=[[2.0, 4.0]],
            status="finished",
        )
    )
    page = MetricsPage()
    page.update_from_history(data, 2)
    labels = [
        page.curve_selector.itemText(index)
        for index in range(page.curve_selector.count())
    ]
    assert "diagnostics.residual" in labels
    assert "diagnostics.new_value" in labels
    assert "vector.0.1" in labels
    assert "status" not in labels
    page.curve_selector.setCurrentIndex(labels.index("diagnostics.residual"))
    values = page.figure.axes[0].lines[0].get_ydata()
    assert values[0] == 0.1 and np.isnan(values[1])
    page.close()


def test_saved_optimizer_parameters_appear_as_named_columns_and_curves(tmp_path):
    _app = QApplication.instance() or QApplication([])
    data = History()
    data.records.append(dict(objective=4.0))
    for weight, peak_z in ((0.5, 0.0), (0.2, 1.1)):
        data.records.append(
            dict(
                objective=3.0,
                optimizers={
                    "body": {
                        "iterations": 12,
                        "solves": 2,
                        "constraint_weights": {"Distance_0": weight},
                        "update_strategy_state": {
                            "tolerance": 0.04,
                            "penalties": {"Distance_0": {"peak_z": peak_z}},
                        },
                    },
                    "density": {"constraint_weights": {"Distance_0": 2.0}},
                },
            )
        )
    page = MetricsPage()
    page.update_from_history(data, 3)
    headers = [
        page.table.horizontalHeaderItem(index).text()
        for index in range(page.table.columnCount())
    ]
    weight_field = tr(
        "ui.history.penalty_field", penalty="Distance_0", field=tr("ui.history.weight")
    )
    body_weight = tr("ui.history.optimizer_field", updater="body", field=weight_field)
    density_weight = tr(
        "ui.history.optimizer_field", updater="density", field=weight_field
    )
    assert body_weight in headers and density_weight in headers
    column = headers.index(body_weight)
    assert [page.table.item(row, column).text() for row in range(3)] == [
        "",
        "0.5",
        "0.2",
    ]
    for key in ("inner_iterations", "inner_solves", "tolerance"):
        assert (
            tr(
                "ui.history.optimizer_field",
                updater="body",
                field=tr(f"ui.history.{key}"),
            )
            in headers
        )
    field = tr(
        "ui.history.penalty_field", penalty="Distance_0", field=tr("ui.history.peak_z")
    )
    violation_column = headers.index(
        tr("ui.history.optimizer_field", updater="body", field=field)
    )
    assert [page.table.item(row, violation_column).text() for row in range(3)] == [
        "",
        "0",
        "1.1",
    ]
    assert len(headers) == 8
    labels = [
        page.curve_selector.itemText(index)
        for index in range(page.curve_selector.count())
    ]
    page.curve_selector.setCurrentIndex(labels.index(body_weight))
    np.testing.assert_equal(
        page.figure.axes[0].lines[0].get_ydata(), [np.nan, 0.5, 0.2]
    )
    page.close()


def test_custom_curve_labels_do_not_overwrite_other_series():
    _app = QApplication.instance() or QApplication([])
    data = History()
    title = tr("ui.widgets.observation_pages.objective")
    data.records.append(dict(objective=1.0, **{title: 2.0}))
    page = MetricsPage()
    page.update_from_history(data, 1)
    assert page.curve_selector.count() == 2
    page.curve_selector.setCurrentIndex(0)
    np.testing.assert_equal(page.figure.axes[0].lines[0].get_ydata(), [1.0])
    page.curve_selector.setCurrentIndex(1)
    np.testing.assert_equal(page.figure.axes[0].lines[0].get_ydata(), [2.0])
    page.close()
