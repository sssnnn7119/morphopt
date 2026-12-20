from __future__ import annotations

import sys

import pytest
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.application.results import ResultSelection
from morphopt.ui.application.runs import RunMode, RunSource, RunSourceKind
from morphopt.ui.i18n import tr
from PySide6.QtCore import Qt
from PySide6.QtWidgets import QApplication, QDialog, QDockWidget, QTreeWidget, QWidget


def test_problem_list_updates_and_locates_invalid_definitions(monkeypatch):
    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    problem = ProblemLibrary.create("shapeopt")
    surface = problem.parts()[0].surfaces[0]
    original = surface.r0
    surface.r0 = -1.0
    window.set_problem(problem)
    try:
        button = window.problems
        assert not window.findChildren(QDockWidget)
        assert button.isEnabled()
        assert button.text() == tr(
            "ui.problems.count", count=len(window._workbench.tree.diagnostics)
        )
        assert button.findChild(QDialog) is None
        button.click()
        dialog = button.findChild(QDialog, "modelProblemsDialog")
        tree = dialog.findChild(QTreeWidget)
        entry = next(
            tree.topLevelItem(index)
            for index in range(tree.topLevelItemCount())
            if tree.topLevelItem(index).data(0, Qt.ItemDataRole.UserRole) is surface
        )
        assert entry.text(1)
        tree.itemClicked.emit(entry, 0)
        assert dialog.result() == QDialog.DialogCode.Accepted
        assert not dialog.isVisible()
        assert window._workbench._last_selected is surface
        assert not window._definition_valid
        surface.r0 = original
        window._workbench.reload()
        assert not window._workbench.tree.has_errors
        assert button.text() == tr("ui.problems.count", count=0)
        assert not button.isEnabled()
        assert window._definition_valid
    finally:
        window.deleteLater()
        app.processEvents()


def test_problem_list_matches_the_invalid_tree_nodes_and_their_tooltips(monkeypatch):
    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    problem = ProblemLibrary.create("shapeopt")
    problem.parts()[0].surfaces[0].r0 = -1
    window.set_problem(problem)
    try:
        button = window.problems
        tree = window._workbench.tree
        assert not button.findChildren(QDialog)
        button.click()
        dialog = button.findChild(QDialog, "modelProblemsDialog")
        listing = dialog.findChild(QTreeWidget)
        assert listing.topLevelItemCount() == len(tree.diagnostics)
        for index, (node, location, message) in enumerate(tree.diagnostics):
            entry = listing.topLevelItem(index)
            assert entry.text(0) == location
            assert entry.text(1) == message
            assert message in tree._node_item[node].toolTip(0)
        dialog.reject()
        window.set_problem(ProblemLibrary.create("shapeopt"))
        assert not button.isEnabled()
        assert button.text() == tr("ui.problems.count", count=0)
    finally:
        window.deleteLater()
        app.processEvents()


def shell(monkeypatch):
    from morphopt.ui import mainwindow, workbench
    from morphopt.ui.widgets import finite_element, observation_pages

    class Viewer(QWidget):
        def refresh_ui(self, context):
            pass

        def apply_language(self):
            pass

        def apply_theme(self):
            pass

    class Viewport(QWidget):
        def rebuild(self, build):
            pass

        def apply_theme(self):
            pass

    monkeypatch.setattr(workbench, "PreviewViewer", Viewer)
    monkeypatch.setattr(observation_pages, "PlotViewport", Viewport)
    monkeypatch.setattr(finite_element, "PlotViewport", Viewport)
    return mainwindow.MainWindow()


def test_analysis_is_unavailable_until_a_task_is_opened(monkeypatch):
    from morphopt.ui import mainwindow

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    assert window._visualization_action in window._theme_menu.actions()
    assert window._visualization_action.text() == tr("ui.visualization.title")
    assert window.navigation.count() == 2
    assert not window.navigation.isTabEnabled(1)
    assert window._observer is None
    assert window._finite_element is None
    assert "export_fea" not in window._menu_actions
    assert not hasattr(window, "export_finite_element")
    window.navigation.setCurrentIndex(1)
    assert window.stack.currentIndex() == 0
    monkeypatch.setattr(window, "_choose_file_path", lambda *args, **kwargs: "")
    window._menu_actions["open_python"].trigger()
    monkeypatch.setattr(mainwindow, "choose_directory", lambda *args: "")
    window._menu_actions["open_result"].trigger()
    assert not window.navigation.isTabEnabled(1)
    assert window._observer is None
    window.deleteLater()
    app.processEvents()


def test_observer_logs_poll_before_first_iteration_and_reset_between_tasks(
    monkeypatch, tmp_path
):
    from morphopt.ui.application.runs import RunProgress

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    window._ensure_observer()
    controls = window._observer
    panel = controls.panel
    logs = tmp_path / "log"
    logs.mkdir()
    path = logs / "morphopt.log"
    path.write_text("initializing\n", encoding="utf-8")
    progress = RunProgress(str(tmp_path), 0, False)
    try:
        controls._show_progress(progress)
        panel.options.setCurrentRow(1)
        page = panel._logs_page
        assert panel.stack.currentWidget() is page
        assert page.text.toPlainText() == "initializing\n"
        with path.open("a", encoding="utf-8") as stream:
            stream.write("still running\n")
        controls._show_progress(progress)
        assert page.text.toPlainText() == "initializing\nstill running\n"
        (logs / "torchfea.log").write_text("FEA started\n", encoding="utf-8")
        controls._show_progress(progress)
        assert page.file_selector.count() == 2
        page.file_selector.setCurrentIndex(page.file_selector.findText("torchfea.log"))
        assert page.text.toPlainText() == "FEA started\n"
        (logs / "another.log").write_text("another file\n", encoding="utf-8")
        controls._show_progress(progress)
        assert page.file_selector.currentText() == "torchfea.log"
        assert page.text.toPlainText() == "FEA started\n"
        panel.apply_language()
        assert panel.stack.currentWidget() is page
        assert page.file_selector.currentText() == "torchfea.log"
        panel.reset()
        assert not page.text.toPlainText()
        assert page.file_selector.count() == 0
        other = tmp_path / "other"
        (other / "log").mkdir(parents=True)
        (other / "log" / "morphopt.log").write_text("next run\n", encoding="utf-8")
        controls._show_progress(RunProgress(str(other), 0, False))
        panel.options.setCurrentRow(1)
        assert page.text.toPlainText() == "next run\n"
    finally:
        window.deleteLater()
        app.processEvents()


def test_history_controls_belong_only_to_visualization_pages(monkeypatch):
    from PySide6.QtCore import Qt

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    try:
        window._ensure_observer()
        panel = window._observer.panel
        assert panel.history_controls.parentWidget() is panel.history_box
        assert panel.history_box.isHidden()
        from morphopt.postprocess.snapshots import SavedComponent

        component = SavedComponent("Part", "part1", "BoundaryPart", {})
        for data in (("component", "Part", component), ("cases", None)):
            panel.options.addItem(data[0])
            panel.options.item(panel.options.count() - 1).setData(
                Qt.ItemDataRole.UserRole,
                data,
            )
        panel.slider.setMaximum(3)
        panel.select_iteration(2)
        for row, page, visible in (
            (2, panel._updatable_structure_page, True),
            (0, panel._metrics_page, False),
            (3, panel.finite_element.view, True),
            (1, panel._logs_page, False),
            (2, panel._updatable_structure_page, True),
        ):
            panel.options.setCurrentRow(row)
            assert panel.stack.currentWidget() is page
            assert panel.history_box.isHidden() is not visible
            assert panel.middle.isHidden() is not visible
            assert panel.slider.value() == 2
            assert not panel.chk_follow.isChecked()
        panel.reset()
        assert panel.history_box.isHidden()
    finally:
        window.deleteLater()
        app.processEvents()


def test_history_export_button_opens_one_dialog(monkeypatch):
    from morphopt.ui.observe_panel import ObserverPanel

    app = QApplication.instance() or QApplication([])
    calls = []
    monkeypatch.setattr(
        ObserverPanel, "_open_history_export", lambda self: calls.append(self)
    )
    window = shell(monkeypatch)
    try:
        window._ensure_observer()
        panel = window._observer.panel
        panel.apply_language()
        assert panel.btn_export_history.parentWidget() is panel.history_box
        assert (
            panel.history_box.layout()
            .itemAt(panel.history_box.layout().count() - 1)
            .widget()
            is panel.btn_export_history
        )
        assert not panel.btn_export_history.isEnabled()
        panel.btn_export_history.setEnabled(True)
        panel.btn_export_history.click()
        assert calls == [panel]
    finally:
        window.deleteLater()
        app.processEvents()


@pytest.mark.parametrize("entry", ["definition_button", "analysis_menu"])
def test_definition_entry_starts_latest_snapshot_and_preserves_it_across_navigation(
    monkeypatch, entry
):
    from morphopt.ui import launcher

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    window.set_problem(ProblemLibrary.create("shapeopt", label="latest definition"))
    window._ensure_observer()
    observer = window._observer
    launched = []
    process = object()
    monkeypatch.setattr(
        launcher,
        "run_job",
        lambda problem: (launched.append(problem.to_dict()), process),
    )
    monkeypatch.setattr(observer._run, "stream_output", lambda _callback: None)
    start = (
        window.start_button.click
        if entry == "definition_button"
        else window._start_optimization_action.trigger
    )
    start()
    assert window.stack.currentWidget() is observer
    assert window.navigation.isTabEnabled(1)
    assert observer.is_running()
    assert observer._timer.isActive()
    assert launched == [window.current_problem().to_dict()]
    assert observer.task_controls.parentWidget() is window.analysis_header
    assert observer.btn_start.isHidden()
    assert not observer.btn_stop.isHidden()
    assert observer._run.definition is not window.current_problem()
    assert not hasattr(observer, "btn_open")
    assert not window._menu_actions["open_python"].isEnabled()
    assert not window._menu_actions["open_result"].isEnabled()

    window.show_definition()
    window.current_problem().label = "subsequent edit"
    assert observer._run.definition.label == "latest definition"
    assert observer.is_running()
    assert observer._timer.isActive()
    assert not window.start_button.isEnabled()
    window.navigation.setCurrentIndex(1)
    assert window.stack.currentWidget() is observer
    assert window._observer is observer
    assert observer._run.process is process
    observer._timer.stop()
    observer._run.process = None
    window.deleteLater()
    app.processEvents()


def test_file_menu_starts_python_without_replacing_the_definition(
    monkeypatch, tmp_path
):
    from morphopt.ui import launcher

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    definition = window.current_problem()
    path = str(tmp_path / "another.py")
    monkeypatch.setattr(window, "_choose_file_path", lambda *args, **kwargs: path)
    window._ensure_observer()
    observer = window._observer
    process = object()
    paths = []
    monkeypatch.setattr(
        launcher,
        "run_py_definition",
        lambda path: (paths.append(path) or str(tmp_path), "another", process),
    )
    monkeypatch.setattr(observer._run, "stream_output", lambda _callback: None)
    window._menu_actions["open_python"].trigger()
    assert paths == [path]
    assert observer.is_running()
    assert observer._timer.isActive()
    assert window.stack.currentWidget() is observer
    assert window.current_problem() is definition
    assert observer.task_label == "another.py"
    assert "another.py" in window.windowTitle()
    observer._timer.stop()
    observer._run.process = None
    window.deleteLater()
    app.processEvents()


def saved_result(tmp_path):
    scripts = tmp_path / "scripts"
    scripts.mkdir()
    ProblemLibrary.save(
        ProblemLibrary.create("shapeopt", label="Archived bending task"),
        scripts / "MAIN_SCRIPT_FOR_RESTART.morph",
    )
    log = tmp_path / "log"
    log.mkdir()
    (log / "history_record.csv").write_text("iteration,objective\n1,2.0\n2,1.0\n")
    models = log / "femodel&results"
    models.mkdir()
    for iteration in (1, 2):
        (models / f"femodel_{iteration}.tfea").touch()
    return str(tmp_path.resolve())


def test_result_menu_shares_folder_and_iteration_with_fea_without_launching(
    monkeypatch, tmp_path
):
    from morphopt.ui import launcher, mainwindow

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    folder = saved_result(tmp_path)
    monkeypatch.setattr(mainwindow, "choose_directory", lambda *args: folder)
    monkeypatch.setattr(
        launcher,
        "run_continue",
        lambda *args, **kwargs: pytest.fail("opening a result launched a worker"),
    )
    window._menu_actions["open_result"].trigger()
    observer = window._observer
    assert window.stack.currentWidget() is observer
    assert window._result_selection == ResultSelection(folder, 2)
    assert observer.btn_start.isEnabled()
    assert not observer.is_running()
    assert not hasattr(window, "analysis_navigation")
    assert window.result_context.folder == folder
    assert window.result_context.toolTip() == folder
    assert not hasattr(window, "result_path")
    window.show_definition()
    assert window.current_problem().label == "Archived bending task"
    assert window._definitions.currentWidget() is window._workbench
    assert window._menu_actions["save"].isEnabled()
    window.navigation.setCurrentIndex(1)
    clipboard = app.clipboard()
    previous_clipboard = clipboard.text()
    try:
        from PySide6.QtCore import Qt
        from PySide6.QtTest import QTest

        window.show()
        app.processEvents()
        QTest.mouseClick(window.result_context, Qt.MouseButton.LeftButton)
        assert clipboard.text() == folder
        assert window.statusBar().currentMessage() == tr(
            "ui.workspace.result_path_copied"
        )
        clipboard.setText("before keyboard activation")
        QTest.keyClick(window.result_context, Qt.Key.Key_Return)
        assert clipboard.text() == folder
    finally:
        clipboard.setText(previous_clipboard)

    window._ensure_observer()
    page = window._finite_element
    imports = []
    monkeypatch.setattr(
        page, "synchronize_result", lambda *selection: imports.append(selection)
    )
    window._show_analysis(finite_element=True)
    assert imports[-1] == (folder, 2)
    assert window.stack.currentWidget() is observer
    assert observer.panel.stack.currentWidget() is page.view
    assert observer.panel.chk_follow.isChecked()
    page.selectionChanged.emit(folder, 1)
    assert observer.panel.slider.value() == 1
    assert window._result_selection == ResultSelection(folder, 1)
    observer.panel.options.setCurrentRow(0)
    observer.panel.slider.setValue(2)
    assert window._result_selection == ResultSelection(folder, 2)
    observer.panel.show_cases()
    assert imports[-1] == (folder, 2)
    window.show_definition()
    window.navigation.setCurrentIndex(1)
    assert window.stack.currentWidget() is observer
    assert observer.panel.stack.currentWidget() is page.view
    assert window._finite_element is page
    assert window.result_context.toolTip() == folder
    page.close_cleanup()
    window.deleteLater()
    app.processEvents()


def test_result_without_a_native_task_is_read_only(monkeypatch, tmp_path):
    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    logs = tmp_path / "log"
    (logs / "views").mkdir(parents=True)
    (logs / "history_record.csv").write_text("iteration,objective\n1,2.0\n")
    window.open_result_folder(tmp_path)
    assert not window._observer.btn_start.isEnabled()
    window.show_definition()
    assert window.current_problem() is None
    assert window._definitions.currentWidget() is window._archived_source
    assert window._archived_source.isReadOnly()
    assert not window._menu_actions["save"].isEnabled()
    window.deleteLater()
    app.processEvents()


def test_open_result_restores_its_definition_and_respects_cancel(monkeypatch, tmp_path):
    from pathlib import Path

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    folder = Path(saved_result(tmp_path))
    problem = ProblemLibrary.create("shapeopt", label="Archived bending task")
    snapshot = folder / "scripts" / "MAIN_SCRIPT_FOR_RESTART.morph"
    ProblemLibrary.save(problem, snapshot)
    original = window.current_problem()
    try:
        monkeypatch.setattr(window, "_confirm_discard", lambda: False)
        window.open_result_folder(folder)
        assert window.current_problem() is original and window._observer is None
        monkeypatch.setattr(window, "_confirm_discard", lambda: True)
        window.open_result_folder(folder)
        assert window._result_selection == ResultSelection(str(folder), 2)
        assert window.stack.currentWidget() is window._observer
        window.show_definition()
        assert window._definitions.currentWidget() is window._workbench
        assert window.current_problem().to_dict() == problem.to_dict()
        assert window._document_path is None
        assert window._menu_actions["save_as"].isEnabled()
    finally:
        window.deleteLater()
        app.processEvents()


@pytest.mark.parametrize("existing_result", [False, True])
def test_invalid_result_and_failed_launch_keep_current_workspace(
    monkeypatch, tmp_path, existing_result
):
    from morphopt.ui import launcher, mainwindow

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    warnings = []
    monkeypatch.setattr(mainwindow, "choose_directory", lambda *args: str(tmp_path))
    monkeypatch.setattr(
        mainwindow.QMessageBox, "warning", lambda *args: warnings.append(args)
    )
    window._menu_actions["open_result"].trigger()
    assert warnings
    assert window._observer is None
    assert not window.navigation.isTabEnabled(1)
    if existing_result:
        saved_result(tmp_path)
        window._menu_actions["open_result"].trigger()
        selection = window._result_selection
    monkeypatch.setattr(
        window, "_choose_file_path", lambda *args, **kwargs: str(tmp_path / "bad.py")
    )

    def fail(_path):
        raise ValueError("invalid script")

    monkeypatch.setattr(launcher, "run_py_definition", fail)
    window._menu_actions["open_python"].trigger()
    assert window.stack.currentIndex() == (1 if existing_result else 0)
    assert window.navigation.isTabEnabled(1) == existing_result
    assert not window._observer.is_running()
    assert window._menu_actions["open_python"].isEnabled()
    if existing_result:
        assert window._result_selection == selection
        assert window._observer._run.folder == str(tmp_path)
        assert window._observer._run.source.kind is RunSourceKind.CONTINUE
        assert window._observer.btn_start.text() == tr("ui.observe_panel.continue")
        assert window.result_context.folder == str(tmp_path)
    window.deleteLater()
    app.processEvents()


@pytest.mark.parametrize("mode,target", [(RunMode.FRESH, None), (RunMode.CONTINUE, 1)])
def test_stop_keeps_result_and_continue_button_resumes_it(
    monkeypatch, tmp_path, mode, target
):
    from types import SimpleNamespace

    from morphopt.ui import launcher, observe_panel
    from PySide6.QtWidgets import QDialog

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    window._ensure_observer()
    window._show_analysis()
    observer = window._observer
    result = tmp_path / "current_task_T1"
    scripts = result / "scripts"
    scripts.mkdir(parents=True)
    ProblemLibrary.save(
        ProblemLibrary.create("shapeopt"), scripts / "MAIN_SCRIPT_FOR_RESTART.morph"
    )
    log = result / "log"
    log.mkdir()
    (log / "morphopt.log").write_text(
        'Start step: 1, device: cpu, solver devices: ["cpu"]\n'
        'Start step: 2, device: cuda:1, solver devices: ["cpu","cuda:0"]\n'
    )
    (log / "history_record.csv").write_text("iteration,objective\n1,2.0\n2,1.0\n")
    process = SimpleNamespace(stdout=None)
    observer._run.process = process
    observer._run.mode = mode
    observer._run.folder = str(result)
    observer._run.last_iteration = 1
    observer.panel._results.folder = str(result)
    observer._timer.start()
    observer._update_buttons()
    stopped = []
    monkeypatch.setattr(launcher, "stop_job", stopped.append)
    monkeypatch.setattr(launcher, "latest_result_dir", lambda *_args: str(result))
    progress = []
    monkeypatch.setattr(observer, "_show_progress", progress.append)
    monkeypatch.setattr(
        observer.panel, "reset", lambda: pytest.fail("stopping reset the result view")
    )

    observer.btn_stop.click()
    assert stopped == [process]
    assert not observer.is_running()
    assert not observer._timer.isActive()
    assert not observer.btn_stop.isEnabled()
    assert observer.btn_stop.isHidden()
    assert not observer.btn_start.isHidden()
    assert observer.btn_start.isEnabled()
    assert observer.btn_start.text() == tr("ui.observe_panel.continue")
    assert observer._run.source == RunSource(
        RunSourceKind.CONTINUE, path=str(result), label=result.name
    )
    assert observer._run.last_iteration == 2
    assert progress[-1].iteration == 2
    assert observer.panel.path_result == str(result)
    assert observer.status.text() == tr(
        "ui.observe_panel.optimization_paused_at_step", iteration=2
    )
    window.show_definition()
    window.navigation.setCurrentIndex(1)
    assert observer.btn_start.isEnabled()

    def accept(dialog):
        assert dialog.step.maximum() == 2
        assert dialog.parent() is observer
        assert dialog.options() == {
            "device": "cuda:1",
            "solver_devices": ["cpu", "cuda:0"],
            "iterations": None,
            "keep_original": False,
        }
        dialog.device.setCurrentText("cpu")
        dialog.workers.setText("cuda:1, cpu")
        dialog.iterations.setValue(5)
        if target is not None:
            dialog.chosen_step.setChecked(True)
            dialog.step.setValue(target)
        return QDialog.DialogCode.Accepted

    monkeypatch.setattr(observe_panel.ContinueDialog, "exec", accept)
    launches = []

    def resume(folder, **options):
        launches.append((folder, options))
        return process

    monkeypatch.setattr(launcher, "run_continue", resume)
    monkeypatch.setattr(
        launcher,
        "run_job",
        lambda *_args: pytest.fail("continuation started a fresh task"),
    )
    observer.btn_start.click()
    assert launches == [
        (
            str(result),
            {
                "target_iteration": target,
                "device": "cpu",
                "solver_devices": ["cuda:1", "cpu"],
                "iterations": 5,
                "keep_original": False,
            },
        )
    ]
    assert observer._run.process is process
    assert observer._run.mode is RunMode.CONTINUE
    assert observer.panel.path_result == str(result)
    assert observer._timer.isActive()
    assert observer._run.source is None
    observer.btn_stop.click()
    assert stopped == [process, process]
    assert observer.btn_start.isEnabled()
    assert observer._run.source.kind is RunSourceKind.CONTINUE
    window.deleteLater()
    app.processEvents()


@pytest.mark.parametrize("missing", ["folder", "history", "restart_script"])
def test_stop_keeps_continue_visible_when_no_restart_is_available(
    monkeypatch, tmp_path, missing
):
    from morphopt.ui import launcher

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    window._ensure_observer()
    window._show_analysis()
    observer = window._observer
    observer._run.process = object()
    if missing != "folder":
        observer._run.folder = str(tmp_path)
        if missing == "history":
            scripts = tmp_path / "scripts"
            scripts.mkdir()
            (scripts / "MAIN_SCRIPT_FOR_RESTART.morph").touch()
        else:
            log = tmp_path / "log"
            log.mkdir()
            (log / "history_record.csv").write_text("iteration,objective\n1,1.0\n")
    monkeypatch.setattr(launcher, "stop_job", lambda _process: None)
    monkeypatch.setattr(observer, "_show_progress", lambda _progress: None)
    monkeypatch.setattr(
        launcher,
        "run_continue",
        lambda *args, **kwargs: pytest.fail("resumed without a saved restart"),
    )
    observer._update_buttons()
    observer.btn_stop.click()
    assert not observer.is_running()
    assert observer.btn_stop.isHidden()
    assert not observer.btn_start.isHidden()
    assert not observer.btn_start.isEnabled()
    assert observer.btn_start.text() == tr("ui.observe_panel.continue")
    assert observer.btn_start.toolTip() == tr(
        "ui.observe_panel.continue_unavailable_hint"
    )
    observer.btn_start.click()
    window.show_definition()
    window.navigation.setCurrentIndex(1)
    assert not observer.btn_start.isHidden()
    assert not observer.btn_start.isEnabled()
    window.deleteLater()
    app.processEvents()


def test_result_path_updates_before_first_iteration_and_resets_for_a_new_task(
    monkeypatch, tmp_path
):
    from types import SimpleNamespace

    from morphopt.ui import launcher
    from morphopt.ui.application.runs import RunProgress

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    window._ensure_observer()
    window._show_analysis()
    observer = window._observer
    assert window.result_context.toolTip() == tr("ui.workspace.result_path_pending")
    folder = tmp_path / "new_result"
    folder.mkdir()
    observer._run.folder = str(folder)
    observer._run.process = SimpleNamespace(stdout=None)
    observer._show_progress(RunProgress(str(folder), 0, True))
    assert window.result_context.folder == str(folder)
    assert window.result_context.toolTip() == str(folder)
    assert window._result_selection is None
    monkeypatch.setattr(launcher, "stop_job", lambda _process: None)
    observer._update_buttons()
    observer.btn_stop.click()
    assert window.result_context.folder == str(folder)
    assert window.result_context.toolTip() == str(folder)

    monkeypatch.setattr(
        window,
        "_choose_file_path",
        lambda *args, **kwargs: str(tmp_path / "another.py"),
    )
    monkeypatch.setattr(
        launcher,
        "run_py_definition",
        lambda _path: (str(tmp_path), "another", SimpleNamespace(stdout=None)),
    )
    window.open_python_optimization()
    assert observer.is_running()
    assert window.result_context.folder is None
    assert window.result_context.toolTip() == tr("ui.workspace.result_path_pending")
    observer._timer.stop()
    observer._run.process = None
    window.deleteLater()
    app.processEvents()


def test_save_remembers_opened_and_saved_definition_path(monkeypatch, tmp_path):
    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    path = tmp_path / "saved.morph"
    choices = []
    monkeypatch.setattr(
        window,
        "_choose_file_path",
        lambda *args, **kwargs: choices.append(args) or str(path),
    )
    assert window.save_morph()
    assert len(choices) == 1
    window.current_problem().label = "updated"
    assert window.save_morph()
    assert len(choices) == 1
    assert ProblemLibrary.load(path).label == "updated"
    window.set_problem(ProblemLibrary.load(path), path=str(path))
    assert window.save_morph()
    assert len(choices) == 1
    assert window._menu_actions["save"].shortcut().toString() == "Ctrl+S"
    window.deleteLater()
    app.processEvents()


def test_fea_page_constructs_and_can_be_left_during_worker_start(monkeypatch):
    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    window._ensure_observer()
    window._show_analysis()
    window._ensure_observer()
    page = window._finite_element
    assert page.loads.columnCount() == 4
    assert all(
        not page.loads.horizontalHeaderItem(column).text().startswith("ui.")
        for column in range(4)
    )
    assert page.export_location.currentData() == "nodes"
    assert set(page.field_checks) == {
        "coordinates",
        "displacement",
        "deformed_coordinates",
        "rp_coordinates",
        "rp_displacement",
        "rp_rotation",
        "rp_deformed_coordinates",
        "element_coordinates",
        "gauss_coordinates",
        "energy",
        "stress",
        "strain",
    }
    # Starting is an active QProcess state even before the child has launched.
    page._process.start(sys.executable, ["-c", "import time; time.sleep(30)"])
    window.navigation.setCurrentIndex(0)
    assert page.is_running()
    page.close_cleanup()
    window.deleteLater()
    app.processEvents()


def test_natural_completion_keeps_the_result_available_for_continuation(
    monkeypatch, tmp_path
):
    from types import SimpleNamespace

    from morphopt.ui import mainwindow

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    folder = saved_result(tmp_path)
    monkeypatch.setattr(mainwindow, "choose_directory", lambda *args: folder)
    window._menu_actions["open_result"].trigger()
    observer = window._observer
    observer._run.process = SimpleNamespace(poll=lambda: 0)
    observer._run.mode = RunMode.CONTINUE
    observer._run.source = None
    observer._timer.start()
    observer._poll_once()
    assert not observer.is_running()
    assert not observer._timer.isActive()
    assert observer._run.source == RunSource(
        RunSourceKind.CONTINUE, path=folder, label=tmp_path.name
    )
    assert observer.btn_start.isEnabled()
    assert observer._run.last_iteration == 2
    assert window._menu_actions["open_result"].isEnabled()
    window.deleteLater()
    app.processEvents()


def test_morph_import_opens_supported_content_before_showing_one_warning(
    monkeypatch, tmp_path
):
    import json

    from PySide6.QtWidgets import QMessageBox

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    data = ProblemLibrary.create("shapeopt", label="Imported partially").to_dict()
    data["version"] = 99
    data["future_option"] = 1
    path = tmp_path / "future.morph"
    path.write_text(json.dumps(data))
    monkeypatch.setattr(window, "_choose_file_path", lambda *args, **kwargs: str(path))
    monkeypatch.setattr(window, "_confirm_discard", lambda: True)
    warnings = []

    def show(message):
        assert window.current_problem().label == "Imported partially"
        assert message.icon() == QMessageBox.Icon.Warning
        warnings.append(message.detailedText())
        return QMessageBox.StandardButton.Ok

    monkeypatch.setattr(QMessageBox, "exec", show)
    try:
        window.open_morph()
        assert len(warnings) == 1
        assert "future_option" in warnings[0]
        assert window._document_path == path.resolve()
    finally:
        window.deleteLater()
        app.processEvents()


def test_load_case_interfaces_use_common_cards_tree_and_edit_history(monkeypatch):
    from morphopt.ui.application.editor_routing import EditorKind, route_editor
    from morphopt.ui.model.problem import LoadCaseNode
    from morphopt.ui.widgets.definition_manager import DefinitionManagerEditor

    app = QApplication.instance() or QApplication([])
    window = shell(monkeypatch)
    problem = ProblemLibrary.create("shapeopt")
    window.set_problem(problem)
    page = window._workbench
    try:
        assert isinstance(page.load_cases, DefinitionManagerEditor)
        name = next(iter(problem.steps.step_values))
        case = LoadCaseNode(problem, name)
        assert route_editor(case).kind is EditorKind.STEPS
        page.tree.setCurrentItem(page.tree._node_item[case])
        assert page._stack.currentWidget() is page.load_cases
        assert page.load_cases._focus == case
        editor = page.load_cases._node_editors[case][0]
        key = next(iter(editor._controls))
        original = case.get_field(key)
        field = editor._controls[key]
        field.setText("0.125")
        field.editingFinished.emit()
        page.refresh_coordinator.refresh_now()
        assert case.get_field(key) == 0.125
        page.undo()
        restored = LoadCaseNode(page.problem, name)
        assert restored.get_field(key) == original
        assert page.tree.currentItem().text(0).endswith("[LoadCase]")
        page.redo()
        assert LoadCaseNode(page.problem, name).get_field(key) == 0.125
    finally:
        window.deleteLater()
        app.processEvents()
