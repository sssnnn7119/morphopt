from __future__ import annotations

import csv
import hashlib
import json
import shutil
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
import pytest
import torch
from morphopt._bindings import torchfea
from morphopt.postprocess import (
    FiniteElementResults,
    IterationModel,
    cpu_torch_defaults,
    export_fields,
)
from morphopt.ui.application import OptimizationRunSession, ProblemLibrary
from morphopt.ui.application.finite_element import FiniteElementSession
from morphopt.ui.application.results import ResultSelection


def edit_load_value(page, row, index, value):
    edit = page.loads.cellWidget(row, 3).edits[index]
    edit.setText(str(value))
    edit.editingFinished.emit()


def test_analysis_worker_changes_loads_without_changing_optimization(iteration_model):
    source, _, original_result = iteration_model
    original_hash = hashlib.sha256(source.model_path.read_bytes()).digest()
    session = FiniteElementSession()
    try:
        session.import_iteration(source)
        assert IterationModel.iterations(source.folder) == (3,)
        assert source.cases() == ("0",)
        session.apply_loads({"body_force": (True, [0.004, 0.0, 0.0])})
        request = session.solve_request()
        process = subprocess.run(
            [sys.executable, "-m", "morphopt.ui.worker", str(request)],
            capture_output=True,
            timeout=45,
        )
        assert process.returncode == 0, process.stderr.decode()
        session.accept_solution()
        assert session.result.GC.abs().max() > original_result.GC.abs().max()
        assert hashlib.sha256(source.model_path.read_bytes()).digest() == original_hash
        assert session.load_values()[0][-1].reshape(-1)[0] == pytest.approx(0.004)
        with pytest.raises(ValueError):
            session.apply_loads({"body_force": (False, [float("nan"), 0.0, 0.0])})
        assert session.load_values()[0][3] is True
        destination = session.directory / "chosen_data.npz"
        request = session.export_request(
            str(destination), "npz", ["energy", "stress", "strain"], location="elements"
        )
        process = subprocess.run(
            [sys.executable, "-m", "morphopt.ui.worker", str(request)],
            capture_output=True,
            timeout=45,
        )
        assert process.returncode == 0, process.stderr.decode()
        with np.load(destination, allow_pickle=False) as archive:
            manifest = json.loads(str(archive["__metadata__"]))
            assert archive["S_Mises"].shape == (64,)
        assert len(manifest["fields"]) == 3
        assert manifest["source"]["iteration"] == 3
    finally:
        session.close()


def test_extension_labels_use_field_descriptions_and_format_names():
    from morphopt.ui.presentation.result_fields import export_format_label, field_label

    assert (
        field_label("custom_field", "Custom physical field") == "Custom physical field"
    )
    assert export_format_label("xyz") == "XYZ (*.xyz)"


def test_result_options_keep_sparse_original_cases_and_separate_model_contexts(
    iteration_model, tmp_path, monkeypatch
):
    source, _, original_result = iteration_model
    session = FiniteElementSession()
    try:
        with cpu_torch_defaults():
            controller = torchfea.load_model(str(source.model_path))
            controller.solver.get_step("0").load_parameters[
                "body_force"
            ].force_density *= 2
            (another_case,) = controller.solve()
            assert another_case.converged
            another_case.save(str(source.model_path.parent / "result_7_iter_3.tres"))
        loads = []
        load_model = torchfea.load_model

        def counted_load(path, **kwargs):
            loads.append(path)
            return load_model(path, **kwargs)

        monkeypatch.setattr(torchfea, "load_model", counted_load)
        options = session.result_options(source.folder, source.iteration)
        assert [entry.source.case for entry in options] == ["0", "7"]
        session.select_result(options[1])
        assert session.load_values()[0][-1].reshape(-1)[0] == pytest.approx(0.004)
        assert torch.allclose(session.result.GC, another_case.GC)
        session.select_result(options[0])
        assert session.load_values()[0][-1].reshape(-1)[0] == pytest.approx(0.002)
        assert torch.allclose(session.result.GC, original_result.GC)
        assert len(loads) == 1
        session.apply_loads({"body_force": (True, [0.01, 0.0, 0.0])})
        session.select_result(options[0])
        assert len(loads) == 2
        assert session.load_values()[0][-1].reshape(-1)[0] == pytest.approx(0.002)

        shutil.copyfile(source.model_path, session.directory / "solved_model.tfea")
        shutil.copyfile(options[0].result_path, session.directory / "result.tres")
        entry = session.accept_solution("first solve log")
        assert session.result_options(source.folder, 3)[-1] == entry
        assert all(
            item.is_original for item in session.result_options(source.folder, 4)
        )
        assert all(
            item.is_original
            for item in session.result_options(str(tmp_path / "other"), 3)
        )
        # An invalid or unconverged worker result must not create a new option.
        with cpu_torch_defaults():
            controller.solver.options.maximum_iteration = 1
            controller.solver.options.maximum_cutbacks = 0
            session.solve_request()
            (rejected,) = controller.solve()
            assert not rejected.converged
            rejected.save(session.directory / "result.tres")
            assert not (session.directory / "result.tres").exists()
        with pytest.raises(torchfea.Error, match="Cannot open archive"):
            session.accept_solution()
        assert len(session.result_options(source.folder, 3)) == 3
        session.select_result(entry)
        assert session.result.converged
        assert entry.log_path.read_text() == "first solve log"
        assert torch.allclose(session.result.GC, original_result.GC)
    finally:
        session.close()


def test_staging_another_definition_does_not_stop_or_mutate_active_run(
    monkeypatch, tmp_path
):
    from morphopt.ui import launcher

    original = ProblemLibrary.create_blank("original")
    process = object()
    monkeypatch.setattr(launcher, "run_job", lambda problem: (None, process))
    monkeypatch.setattr(launcher, "run_root_for", lambda problem: str(tmp_path))
    monkeypatch.setattr(
        launcher,
        "stop_job",
        lambda process: pytest.fail("staging stopped an active job"),
    )
    session = OptimizationRunSession()
    session.set_definition(original)
    session.start_definition(session.definition)
    submitted = session.definition
    original.label = "edited outside observer"
    session.set_definition(ProblemLibrary.create_blank("next run"))
    assert session.process is process
    assert session.definition.label == "next run"
    assert submitted.label == "original"


def test_fea_widget_solves_and_exports_after_being_hidden(
    iteration_model, monkeypatch, tmp_path
):
    from morphopt.ui.widgets import finite_element
    from PySide6.QtWidgets import QApplication, QWidget

    app = QApplication.instance() or QApplication([])

    class Viewport(QWidget):
        def rebuild(self, build):
            pass

        def apply_theme(self):
            pass

    monkeypatch.setattr(finite_element, "PlotViewport", Viewport)
    source, _, original_result = iteration_model
    page = finite_element.FiniteElementPage()
    try:
        page.import_iteration(source.folder, source.iteration)
        assert len(page.cases) == 1
        original_entry = page.current_result
        assert original_entry.is_original
        assert page.loads.rowCount() == 1
        assert page.loads.item(0, 2).text() == "body-1 · C3D8"
        edit_load_value(page, 0, 0, 0.004)
        assert page.session.result is None
        # Returning from the observer at the same iteration must retain edits.
        edited_model = page.session.controller
        page.synchronize_result(source.folder, source.iteration)
        assert page.session.controller is edited_model
        assert page.loads.cellWidget(0, 3).value() == [0.004, 0.0, 0.0]
        page.start_analysis()
        page.hide()

        def wait_for_job():
            deadline = time.monotonic() + 45
            while page.is_running() and time.monotonic() < deadline:
                app.processEvents()
                time.sleep(0.01)
            app.processEvents()
            assert not page.is_running(), page.output.toPlainText()

        wait_for_job()
        assert page.session.result is not None, page.output.toPlainText()
        assert page.session.result.GC.abs().max() > original_result.GC.abs().max()
        assert len(page.cases) == 2
        first_entry = page.current_result
        assert first_entry.number == 1
        first_gc = page.session.result.GC.clone()
        assert "FEA completed." in first_entry.log_path.read_text()
        page.synchronize_result(source.folder, source.iteration)
        assert page.current_result == first_entry
        assert torch.allclose(page.session.result.GC, first_gc)
        edit_load_value(page, 0, 0, 0.006)
        page.start_analysis()
        wait_for_job()
        assert len(page.cases) == 3
        second_entry = page.current_result
        assert second_entry.number == 2
        second_gc = page.session.result.GC.clone()
        assert second_gc.abs().max() > first_gc.abs().max()

        # Selecting a case restores its model, loads, solution, and own solver log.
        page.layers.tree.setCurrentItem(
            page.layers.tree.topLevelItem(page.cases.index(original_entry))
        )
        assert page.session.load_values()[0][-1].reshape(-1)[0] == pytest.approx(0.002)
        assert torch.allclose(page.session.result.GC, original_result.GC)
        page.layers.tree.setCurrentItem(
            page.layers.tree.topLevelItem(page.cases.index(first_entry))
        )
        assert page.session.load_values()[0][-1].reshape(-1)[0] == pytest.approx(0.004)
        assert torch.allclose(page.session.result.GC, first_gc)
        assert "FEA completed." in page.output.toPlainText()
        page.apply_language()
        assert len(page.cases) == 3
        assert page.current_result == first_entry
        assert torch.allclose(page.session.result.GC, first_gc)
        from morphopt.ui.widgets.file_dialogs import SaveFileSelection

        choices = iter(
            [
                SaveFileSelection(tmp_path / "chosen_nodes.csv", "csv"),
                SaveFileSelection(tmp_path / "chosen_elements.npz", "npz"),
            ]
        )
        monkeypatch.setattr(
            finite_element, "choose_save_file", lambda *args: next(choices)
        )
        page.export_fields()
        wait_for_job()
        with (tmp_path / "chosen_nodes.csv").open(encoding="utf-8-sig") as stream:
            rows = list(csv.DictReader(stream))
        exported_max = max(
            abs(float(row[component]))
            for row in rows
            for component in ("U1", "U2", "U3")
        )
        assert exported_max == pytest.approx(float(first_gc.abs().max()))
        assert "S_Mises" not in rows[0]
        page.export_location.setCurrentIndex(page.export_location.findData("elements"))
        for key in ("element_coordinates", "gauss_coordinates", "strain"):
            page.field_checks[key].setChecked(False)
        page.export_fields()
        wait_for_job()
        with np.load(tmp_path / "chosen_elements.npz", allow_pickle=False) as data:
            manifest = json.loads(str(data["__metadata__"]))
            assert data["S_Mises"].shape == (64,)
            assert "U1" not in data and "E11" not in data and "X" not in data
            assert {field["key"] for field in manifest["fields"]} == {
                "energy",
                "stress",
            }
            assert manifest["source"]["analysis_number"] == 1
            assert manifest["source"]["result_id"] == first_entry.key
        assert not list(tmp_path.glob("fea_iter_*"))

        # Native export includes every saved result, independent of the selected
        # case, record location or checked CSV/NPZ columns above.
        native_parent = tmp_path / "native_exports"
        monkeypatch.setattr(
            finite_element, "choose_directory", lambda *args: str(native_parent)
        )
        monkeypatch.setattr(
            finite_element.QInputDialog,
            "getText",
            lambda *args, **kwargs: ("actuator", True),
        )
        page.native_export_button.click()
        assert not page.native_export_button.isEnabled()
        wait_for_job()
        archive = native_parent / "actuator"
        native_manifest = json.loads((archive / "actuator_manifest.json").read_text())
        assert [path.name for path in archive.glob("*_femodel.tfea")] == [
            "actuator_femodel.tfea"
        ]
        assert {path.name for path in archive.glob("*.t*")} == {
            "actuator_femodel.tfea",
            "actuator_case0.tres",
            "actuator_analysis1.tres",
            "actuator_analysis2.tres",
        }
        assert native_manifest["iteration"] == 3
        assert [entry["key"] for entry in native_manifest["results"]] == [
            original_entry.key,
            first_entry.key,
            second_entry.key,
        ]
        assert len(page.cases) == 3
        assert page.current_result == first_entry
        expected_results = (original_result.GC, first_gc, second_gc)
        with cpu_torch_defaults():
            for entry, expected in zip(
                native_manifest["results"], expected_results, strict=True
            ):
                model = torchfea.load_model(str(archive / entry["model"]))
                result = torchfea.solver.StaticResult.load(
                    str(archive / entry["result"])
                )
                runtime = model.initialize()
                runtime.apply(None, result.work_condition)
                assert result.gc.numel() == runtime.get_num_gc_dofs()
                assert torch.allclose(result.GC, expected)
        assert str(archive) in page.output.toPlainText()

        # Editing or restoring an original must not mutate previously completed analyses.
        page.layers.tree.setCurrentItem(
            page.layers.tree.topLevelItem(page.cases.index(second_entry))
        )
        assert torch.allclose(page.session.result.GC, second_gc)
        edit_load_value(page, 0, 0, 0.009)
        assert page.session.result is None
        assert page.native_export_button.isEnabled()
        original_files = {path.name: path.read_bytes() for path in archive.glob("*.t*")}
        page.native_export_button.click()
        wait_for_job()
        second_archive = native_parent / "actuator_2"
        assert {
            path.name: path.read_bytes() for path in second_archive.glob("*.t*")
        } == original_files
        assert {
            path.name: path.read_bytes() for path in archive.glob("*.t*")
        } == original_files
        assert page.loads.cellWidget(0, 3).value() == [0.009, 0.0, 0.0]
        assert page.session.result is None
        page.apply_language()
        assert page.loads.cellWidget(0, 3).value() == [0.009, 0.0, 0.0]
        assert page.session.result is None
        page.layers.tree.setCurrentItem(
            page.layers.tree.topLevelItem(page.cases.index(original_entry))
        )
        assert page.current_result.is_original
        assert page.session.load_values()[0][-1].reshape(-1)[0] == pytest.approx(0.002)
        page.layers.tree.setCurrentItem(
            page.layers.tree.topLevelItem(page.cases.index(second_entry))
        )
        assert page.session.load_values()[0][-1].reshape(-1)[0] == pytest.approx(0.006)
        assert torch.allclose(page.session.result.GC, second_gc)
        page.import_iteration(source.folder, source.iteration)
        assert len(page.cases) == 3
        assert page.current_result == second_entry
    finally:
        page.close_cleanup()
        page.deleteLater()
        app.processEvents()


def test_reference_point_exports_use_solved_six_dof_state(
    iteration_model, tmp_path, monkeypatch
):
    from morphopt.ui.widgets import finite_element
    from morphopt.ui.widgets.file_dialogs import SaveFileSelection
    from PySide6.QtWidgets import QApplication, QWidget

    source, controller, _ = iteration_model
    with cpu_torch_defaults():
        for name, position in [
            ("RP_tip", [1.0, 0.5, 0.5]),
            ("RP_base", [0.0, 0.5, 0.5]),
        ]:
            controller.definition.add_reference_point(
                torchfea.assembly.ReferencePointDefinition(
                    torchfea.assembly.ReferencePointParameters(position)
                ),
                name,
            )
        controller.definition.add_constraint(
            torchfea.constraints.CoupleDefinition("body-1", "nodes_xmax", "RP_tip"),
            "tip_couple",
        )
        controller.definition.add_boundary(
            torchfea.boundarys.BoundaryConditionRpDefinition("RP_base"), "fixed_rp"
        )
        controller.definition.add_load(
            torchfea.loads.MomentDefinition("RP_tip"), "moment"
        )
        controller.solver.get_step("0").load_parameters["moment"] = (
            torchfea.loads.MomentParameters([0.0, 1e-4, 0.0])
        )
        controller.initialize()
        (result,) = controller.solve()
        assert result.converged
        controller.save_model(str(source.model_path))
        result.save(str(source.model_path.parent / "result_0_iter_3.tres"))
        runtime = controller.assembly
        start, end = runtime.get_rgc_slice("RP_tip")
        tip_dofs = runtime.gc_to_rgc(result.gc)[start:end].detach().cpu().numpy()
        assert np.linalg.norm(tip_dofs[3:]) > 0
    expected_fields = {
        "rp_coordinates",
        "rp_displacement",
        "rp_rotation",
        "rp_deformed_coordinates",
    }
    assert (
        set(
            FiniteElementResults(controller, result).available_fields(
                "reference_points"
            )
        )
        == expected_fields
    )
    path = export_fields(
        controller,
        result,
        tmp_path / "reference_points.csv",
        location="reference_points",
    )
    with path.open(encoding="utf-8-sig") as stream:
        rows = list(csv.DictReader(stream))
    assert [row["reference_point"] for row in rows] == ["RP_base", "RP_tip"]
    assert [row["reference_point_id"] for row in rows] == ["1", "2"]
    row = rows[1]
    assert [float(row[key]) for key in ("X", "Y", "Z")] == pytest.approx(
        [1.0, 0.5, 0.5]
    )
    assert [float(row[key]) for key in ("U1", "U2", "U3")] == pytest.approx(
        tip_dofs[:3]
    )
    assert [float(row[key]) for key in ("UR1", "UR2", "UR3")] == pytest.approx(
        tip_dofs[3:]
    )
    assert float(row["UR"]) == pytest.approx(np.linalg.norm(tip_dofs[3:]))
    assert float(row["x"]) == pytest.approx(1.0 + tip_dofs[0])
    assert "integration_point" not in row and "instance" not in row
    selected = export_fields(
        controller,
        result,
        tmp_path / "rotation_only.csv",
        location="reference_points",
        fields=["rp_rotation"],
    )
    with selected.open(encoding="utf-8-sig") as stream:
        assert next(csv.reader(stream)) == [
            "reference_point_id",
            "reference_point",
            "UR1",
            "UR2",
            "UR3",
            "UR",
        ]

    app = QApplication.instance() or QApplication([])

    class Viewport(QWidget):
        def rebuild(self, build):
            pass

        def apply_theme(self):
            pass

    monkeypatch.setattr(finite_element, "PlotViewport", Viewport)
    page = finite_element.FiniteElementPage()
    try:
        page.import_iteration(source.folder, source.iteration)
        page.export_location.setCurrentIndex(
            page.export_location.findData("reference_points")
        )
        assert page.export_button.isEnabled()
        assert page.no_reference_points.isHidden()
        assert {
            key for key, check in page.field_checks.items() if not check.isHidden()
        } == expected_fields
        destination = tmp_path / "chosen_rp.npz"
        monkeypatch.setattr(
            finite_element,
            "choose_save_file",
            lambda *args: SaveFileSelection(destination, "npz"),
        )
        page.export_fields()
        deadline = time.monotonic() + 45
        while page.is_running() and time.monotonic() < deadline:
            app.processEvents()
            time.sleep(0.01)
        app.processEvents()
        assert not page.is_running(), page.output.toPlainText()
        assert destination.is_file(), page.output.toPlainText()
        with np.load(destination, allow_pickle=False) as data:
            assert data["reference_point"].tolist() == ["RP_base", "RP_tip"]
            assert data["UR2"][1] == pytest.approx(tip_dofs[4])
            assert data["U1"][1] == pytest.approx(tip_dofs[0])
            assert (
                json.loads(str(data["__metadata__"]))["location"] == "reference_points"
            )
    finally:
        page.close_cleanup()
        page.deleteLater()
        app.processEvents()


def test_model_without_reference_points_disables_rp_export(
    iteration_model, monkeypatch, tmp_path
):
    from morphopt.ui.widgets import finite_element
    from PySide6.QtWidgets import QApplication, QWidget

    source, controller, result = iteration_model
    assert (
        FiniteElementResults(controller, result).available_fields("reference_points")
        == ()
    )
    with pytest.raises(ValueError, match="no data"):
        export_fields(
            controller,
            result,
            tmp_path / "empty_rp.csv",
            location="reference_points",
            fields=["rp_rotation"],
        )
    assert not (tmp_path / "empty_rp.csv").exists()
    app = QApplication.instance() or QApplication([])

    class Viewport(QWidget):
        def rebuild(self, build):
            pass

        def apply_theme(self):
            pass

    monkeypatch.setattr(finite_element, "PlotViewport", Viewport)
    page = finite_element.FiniteElementPage()
    try:
        page.import_iteration(source.folder, source.iteration)
        page.export_location.setCurrentIndex(
            page.export_location.findData("reference_points")
        )
        assert not page.export_button.isEnabled()
        assert not page.no_reference_points.isHidden()
        page.export_location.setCurrentIndex(page.export_location.findData("nodes"))
        assert page.export_button.isEnabled()
        assert page.no_reference_points.isHidden()
    finally:
        page.close_cleanup()
        page.deleteLater()
        app.processEvents()


def test_analysis_views_share_selection_and_keep_fea_edits_during_navigation(
    iteration_model, monkeypatch
):
    from pathlib import Path

    from morphopt.ui import mainwindow, workbench
    from morphopt.ui.widgets import finite_element, observation_pages
    from PySide6.QtWidgets import QApplication, QWidget

    app = QApplication.instance() or QApplication([])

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
    source, _, _ = iteration_model
    folder = Path(source.folder)
    scripts = folder / "scripts"
    scripts.mkdir()
    ProblemLibrary.save(
        ProblemLibrary.create("simp"), scripts / "MAIN_SCRIPT_FOR_RESTART.morph"
    )
    history = folder / "log/history_record.csv"
    history.write_text("iteration,objective\n1,3.0\n2,2.0\n3,1.0\n")
    shutil.copyfile(source.model_path, source.model_path.with_name("femodel_2.tfea"))
    shutil.copyfile(
        source.model_path.parent / "result_0_iter_3.tres",
        source.model_path.parent / "result_0_iter_2.tres",
    )
    monkeypatch.setattr(mainwindow, "choose_directory", lambda *args: source.folder)
    window = mainwindow.MainWindow()
    try:
        window._menu_actions["open_result"].trigger()
        observer = window._observer
        window._show_analysis(finite_element=True)
        page = window._finite_element
        assert page.session.source.iteration == observer.panel.slider.value() == 3
        edit_load_value(page, 0, 0, 0.004)
        private_model = page.session.controller
        window.show_definition()
        window.navigation.setCurrentIndex(1)
        assert window.stack.currentWidget() is observer
        assert observer.panel.stack.currentWidget() is page.view
        assert page.session.controller is private_model
        assert page.loads.cellWidget(0, 3).value() == [0.004, 0.0, 0.0]
        page.iterations.setCurrentIndex(page.iterations.findData(2))
        assert observer.panel.slider.value() == page.session.source.iteration == 2
        assert window._result_selection == ResultSelection(source.folder, 2)

        # A background optimization may finish more steps while an FEA worker
        # uses its pinned copy. Neither navigation nor polling can replace it.
        page._process.start(sys.executable, ["-c", "import time; time.sleep(5)"])
        page._update_buttons()
        assert not observer.panel.slider.isEnabled()
        history.write_text("iteration,objective\n1,3.0\n2,2.0\n3,1.0\n4,0.5\n")
        observer.panel.show_iteration(source.folder, 4)
        assert observer.panel.slider.maximum() == 4
        assert observer.panel.slider.value() == 2
        assert page.session.source.iteration == 2
        window.show_definition()
        window.navigation.setCurrentIndex(1)
        assert page.is_running()
        assert page.session.source.iteration == 2
    finally:
        if window._finite_element is not None:
            window._finite_element.close_cleanup()
        window.deleteLater()
        app.processEvents()


def test_fea_contours_rebuild_with_axes_and_follow_selected_solution(
    iteration_model, monkeypatch
):
    from morphopt.ui.widgets import finite_element
    from PySide6.QtWidgets import QApplication, QWidget

    app = QApplication.instance() or QApplication([])

    class Plotter:
        def __init__(self):
            self.meshes = []
            self.axes = None

        def add_mesh(self, mesh, **kwargs):
            self.meshes.append((mesh, kwargs))

        def add_axes(self, **kwargs):
            self.axes = kwargs

    class Viewport(QWidget):
        def rebuild(self, build):
            self.plotter = Plotter()
            build(self.plotter)

        def apply_theme(self):
            pass

    monkeypatch.setattr(finite_element, "PlotViewport", Viewport)
    source, _, _ = iteration_model
    page = finite_element.FiniteElementPage()
    try:
        page.import_iteration(source.folder, source.iteration)
        page.show()
        app.processEvents()
        assert page.display_field.findData("S_Mises") >= 0
        for field in ("U", "S_Mises", "S12", "E33", "strain_energy_density"):
            page.display_field.setCurrentIndex(page.display_field.findData(field))
            page._render()
            plotter = page.viewport.plotter
            assert plotter.axes["interactive"] is False
            assert plotter.axes["color"] == finite_element.theme_manager.palette.text
            mesh, kwargs = plotter.meshes[0]
            assert kwargs["scalars"] == field
            assert np.isfinite(mesh.point_data[field]).all()
            assert kwargs["scalar_bar_args"]["title"] == field
        page.deformed.setChecked(False)
        undeformed_values = page.viewport.plotter.meshes[0][0].point_data[field].copy()
        page.deformed.setChecked(True)
        np.testing.assert_allclose(
            page.viewport.plotter.meshes[0][0].point_data[field], undeformed_values
        )
        # Editing invalidates the old result and its cached fields immediately.
        edit_load_value(page, 0, 0, 0.004)
        assert page._result_fields is None
        assert not page.display_field.isEnabled()
        assert "scalars" not in page.viewport.plotter.meshes[0][1]
        assert page.viewport.plotter.axes is not None
        page._load_selected()
        assert page.display_field.isEnabled()
        assert page.display_field.currentData() == field
        assert not page._render_pending, page.output.toPlainText()
        assert "scalars" in page.viewport.plotter.meshes[0][1]
    finally:
        page.hide()
        page.close_cleanup()
        page.deleteLater()
        app.processEvents()


def test_native_export_keeps_sparse_cases_and_filters_other_iterations(
    iteration_model, tmp_path
):
    from morphopt.postprocess import NativeResultSnapshot, export_native_results

    source, _, result = iteration_model
    # Sparse original case numbers must survive; unrelated iteration 4 is excluded.
    shutil.copyfile(
        source.model_path.parent / "result_0_iter_3.tres",
        source.model_path.parent / "result_7_iter_3.tres",
    )
    shutil.copyfile(source.model_path, source.model_path.parent / "femodel_4.tfea")
    shutil.copyfile(
        source.model_path.parent / "result_0_iter_3.tres",
        source.model_path.parent / "result_0_iter_4.tres",
    )
    session = FiniteElementSession()
    try:
        session.import_iteration(source)
        request = json.loads(
            session.native_export_request(
                str(tmp_path / "native"), "actuator"
            ).read_text()
        )
        archive = export_native_results(
            request["destination"],
            name=request["name"],
            iteration=request["iteration"],
            model_path=request["model_path"],
            source=request["source"],
            results=tuple(
                NativeResultSnapshot(**entry) for entry in request["results"]
            ),
        )
        assert {path.name for path in archive.iterdir()} == {
            "actuator_femodel.tfea",
            "actuator_case0.tres",
            "actuator_case7.tres",
            "actuator_manifest.json",
        }
        manifest = json.loads((archive / "actuator_manifest.json").read_text())
        assert [entry["case"] for entry in manifest["results"]] == ["0", "7"]
        with cpu_torch_defaults():
            loaded = torchfea.solver.StaticResult.load(
                str(archive / "actuator_case7.tres")
            )
            assert torch.allclose(loaded.GC, result.GC)
        assert (
            source.model_path.read_bytes()
            == (archive / "actuator_femodel.tfea").read_bytes()
        )
    finally:
        session.close()


def test_native_export_failure_cleans_new_directory_and_preserves_existing(
    iteration_model, tmp_path, monkeypatch
):
    import shutil

    from morphopt.postprocess import NativeResultSnapshot, export_native_results

    source, _, _ = iteration_model
    session = FiniteElementSession()
    try:
        session.import_iteration(source)
        request = json.loads(
            session.native_export_request(
                str(tmp_path / "native"), "actuator"
            ).read_text()
        )
        arguments = dict(
            name=request["name"],
            iteration=request["iteration"],
            model_path=request["model_path"],
            source=request["source"],
            results=tuple(
                NativeResultSnapshot(**entry) for entry in request["results"]
            ),
        )
        first = export_native_results(request["destination"], **arguments)
        before = {path.name: path.read_bytes() for path in first.iterdir()}
        copyfile = shutil.copyfile

        def fail_after_model(source, target):
            if Path(target).name == "actuator_case0.tres":
                raise OSError("disk full")
            return copyfile(source, target)

        monkeypatch.setattr(shutil, "copyfile", fail_after_model)
        with pytest.raises(OSError, match="disk full"):
            export_native_results(request["destination"], **arguments)
        assert {path.name: path.read_bytes() for path in first.iterdir()} == before
        assert sorted(path.name for path in first.parent.iterdir()) == [first.name]
    finally:
        session.close()


def test_case_layer_selection_and_reanalysis_source_stay_synchronized(
    iteration_model, monkeypatch
):
    from morphopt.ui.widgets import finite_element
    from PySide6.QtCore import Qt
    from PySide6.QtWidgets import QApplication, QWidget

    app = QApplication.instance() or QApplication([])

    class Viewport(QWidget):
        def rebuild(self, draw):
            pass

        def apply_theme(self):
            pass

    monkeypatch.setattr(finite_element, "PlotViewport", Viewport)
    source, controller, _ = iteration_model
    loads = []
    load_model = torchfea.load_model

    def counted_load(path, **kwargs):
        loads.append(path)
        return load_model(path, **kwargs)

    monkeypatch.setattr(torchfea, "load_model", counted_load)
    original = source.model_path.parent / "result_0_iter_3.tres"
    with cpu_torch_defaults():
        controller.solver.get_step("0").load_parameters["body_force"].force_density *= 2
        (other_result,) = controller.solve()
        other_result.save(str(original.with_name("result_7_iter_3.tres")))
    page = finite_element.FiniteElementPage()
    try:
        page.import_iteration(source.folder, 3)
        assert page.layers.tree.topLevelItemCount() == 2
        with cpu_torch_defaults():
            first_scene = page._case_geometry(page.cases[0], "U")
            second_scene = page._case_geometry(page.cases[1], "U")
        assert second_scene[1]["body-1"].max() > first_scene[1]["body-1"].max()
        assert page.session.load_values()[0][-1][0] == pytest.approx(0.002)
        assert len(loads) == 1
        assert isinstance(page.cases, tuple)
        assert not any(key == "ui.fea.result_selection" for _, key in page._texts)
        page.layers.tree.topLevelItem(1).setCheckState(0, Qt.CheckState.Checked)
        page.layers.tree.setCurrentItem(page.layers.tree.topLevelItem(1))
        assert page.current_result == page.cases[1]
        assert page.session.selected_result.source.case == "7"
        assert page.session.load_values()[0][-1][0] == pytest.approx(0.004)
        page.layers.opacity.setValue(0.4)
        page.layers.tree.setCurrentItem(page.layers.tree.topLevelItem(0))
        assert page.layers.tree.currentItem() is page.layers.tree.topLevelItem(0)
        assert page.layers.styles["original_7"]["opacity"] == 0.4
        assert page.session.load_values()[0][-1][0] == pytest.approx(0.002)
        assert all(layer["visible"] for layer in page.layers.styles.values())
        with cpu_torch_defaults():
            assert page._case_geometry(page.cases[0], "U")[0] is first_scene[0]
            assert page._case_geometry(page.cases[1], "U")[0] is second_scene[0]
        assert len(loads) == 1
    finally:
        page.close_cleanup()
        page.deleteLater()
        app.processEvents()
