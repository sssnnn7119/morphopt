"""The common history-export lifecycle with real worker subprocesses."""

import json
import sys
import time

import numpy as np
import pytest
from morphopt.ui.i18n import tr
from morphopt.ui.widgets import history_export
from morphopt.ui.widgets.file_dialogs import SaveFileSelection
from PIL import Image
from PySide6.QtCore import QProcess
from PySide6.QtGui import QColor
from PySide6.QtWidgets import QApplication, QDialog, QMessageBox


@pytest.fixture
def export_ui(monkeypatch):
    app = QApplication.instance() or QApplication([])
    messages, errors = [], []
    monkeypatch.setattr(
        QMessageBox,
        "information",
        lambda parent, title, message: messages.append(message),
    )
    monkeypatch.setattr(
        QMessageBox, "exec", lambda dialog: errors.append(dialog.detailedText())
    )
    return app, messages, errors


def wait_for_export(app, dialog):
    deadline = time.monotonic() + 45
    while dialog._active and time.monotonic() < deadline:
        app.processEvents()
        time.sleep(0.01)
    app.processEvents()
    assert not dialog._active
    assert dialog._process.state() == QProcess.ProcessState.NotRunning


def export_dialog(archive, target=None):
    from morphopt.ui.application.results import ResultSession

    session = ResultSession()
    session.load_iteration(str(archive.folder), 2)
    return history_export.HistoryExportDialog(
        session,
        2,
        {},
        (150, 150),
        {
            "background": "white",
            "deformation_color": "blue",
            "geometry_color": "blue",
            "boundary_shell_opacity": 0.4,
            "mesh_ambient": 0.2,
            "mesh_diffuse": 0.7,
            "mesh_specular": 0.2,
            "mesh_specular_power": 30,
        },
        initial_target=target,
    )


def test_archived_geometry_never_imports_legacy_code(design_archive, tmp_path):
    from morphopt.postprocess import export_design_components

    script = design_archive.folder / "scripts/MAIN_SCRIPT_FOR_RESTART.py"
    marker = tmp_path / "executed"
    script.write_text(f"open({str(marker)!r}, 'w').close()")
    selections = [{"category": "Part", "name": "actuator", "mode": "all_surfaces"}]
    outputs = export_design_components(
        str(design_archive.folder), 2, str(tmp_path), selections
    )
    assert {path.name for path in outputs} == {"surface_0.stl", "surface_1.stl"}
    assert not marker.exists()


@pytest.fixture
def simp_archive(tmp_path):
    import pyvista as pv
    from morphopt.postprocess import OptimizationArchive

    archive = OptimizationArchive(tmp_path / "run")
    material = archive.log_folder / "materials/body"
    material.mkdir(parents=True)
    (archive.log_folder / "history_record.csv").write_text(
        "iteration,objective\n1,1.0\n2,0.9\n"
    )
    views = archive.log_folder / "views"
    views.mkdir()
    grid = pv.ImageData(dimensions=(41, 5, 5), spacing=(2, 2, 2))
    grid.point_data["density"] = np.ones(grid.n_points)
    grid.field_data["density_max"] = [1.0]
    scene = pv.MultiBlock()
    scene["Material"] = pv.MultiBlock(
        {
            "body": pv.MultiBlock(
                {
                    "SIMP_BSPFieldMaterials": pv.MultiBlock({"mesh_0": grid}),
                }
            )
        }
    )
    scene["Displacement"] = pv.MultiBlock()
    scene.save(views / "iteration_000002.vtm")
    cps = np.full((40, 4, 4), 0.4)
    cps[:20] = 2.0
    np.savez(
        material / "simp_material_iter_2.npz",
        cps=cps,
        bsp_size=cps.shape,
        bounding_box=[0.0, 80.0, 0.0, 8.0, 0.0, 8.0],
        degree=[2],
    )

    scripts = archive.folder / "scripts"
    scripts.mkdir()
    body = {"name": "body", "params": {"simp_ratio_min": 0.01, "materialpenalty": 3}}
    materials = {"kind": "materials", "children": [body]}
    (scripts / "MAIN_SCRIPT_FOR_RESTART.morph").write_text(
        json.dumps({"root": {"children": [materials]}})
    )
    return archive


def test_simp_density_uses_saved_interpolation_and_full_density_scale(
    simp_archive, tmp_path
):
    import pyvista as pv
    from morphopt.postprocess import export_design_components

    selection = {"category": "Material", "name": "body", "mode": "density_field"}
    (path,) = export_design_components(
        str(simp_archive.folder), 2, str(tmp_path), [selection]
    )
    grid = pv.read(path)
    assert grid.dimensions == (41, 5, 5)
    assert grid.field_data["density_max"][0] == 1.0
    rho = 1 / (1 + np.exp(-np.array([2.0, 0.4])))
    expected = 0.01 + 0.99 * rho / (1 + 3 * (1 - rho))
    np.testing.assert_allclose(grid.point_data["density"][[0, -1]], expected)


def test_simp_voxel_settings_reach_archived_obj(
    export_ui, simp_archive, tmp_path, monkeypatch
):
    import pyvista as pv

    app, _, errors = export_ui
    destination = tmp_path / "export"
    monkeypatch.setattr(
        history_export, "choose_save_directory", lambda *args: str(destination)
    )
    dialog = export_dialog(simp_archive)
    dialog.tabs.setCurrentIndex(1)
    assert not dialog.component_form.isRowVisible(dialog.voxel_size)
    dialog.component_mode.setCurrentIndex(dialog.component_mode.findData("voxel_obj"))
    assert dialog.component_form.isRowVisible(dialog.voxel_threshold)
    dialog.voxel_size.setValue(2.0)
    dialog.voxel_threshold.setValue(0.7)
    dialog.export.click()
    wait_for_export(app, dialog)
    assert not errors, errors
    mesh = pv.read(destination / "body" / "voxels.obj")
    # Only the high-density half of the 80-unit gripper remains, on a 2-unit X grid.
    x = np.unique(mesh.points[:, 0])
    assert 38 <= x[-1] <= 42
    np.testing.assert_array_equal(np.diff(x), 2)


def test_mixed_boundary_writes_step_and_stl_together(
    export_ui, design_archive, tmp_path, monkeypatch
):
    import pyvista as pv
    from morphopt.postprocess import export_design_components

    dialog = export_dialog(design_archive)
    dialog.tabs.setCurrentIndex(1)
    choices = dialog.surface_choices
    assert [c.currentData() for c in choices] == ["stl", "stl"]
    assert [c.count() for c in choices] == [2, 2]
    choices[1].setCurrentIndex(choices[1].findData("stp"))
    request = {}
    destination = tmp_path / "mixed"
    monkeypatch.setattr(
        dialog, "_start", lambda data, destination: request.update(data)
    )
    monkeypatch.setattr(
        history_export, "choose_save_directory", lambda *args: str(destination)
    )
    dialog.export.click()
    paths = export_design_components(
        str(design_archive.folder),
        request["iteration"],
        str(destination),
        request["selections"],
    )
    assert {path.name for path in paths} == {"surface_0.stl", "surface_1.stp"}
    mesh = pv.read(destination / "actuator" / "surface_0.stl")
    assert mesh.n_open_edges == 0 and mesh.n_cells > 0
    assert "MANIFOLD_SOLID_BREP" in (destination / "actuator/surface_1.stp").read_text()
    dialog.reject()


def test_periodic_bsp_step_has_closed_solid(tmp_path):
    from morphopt.postprocess.exports.components import _write_bsp_step

    rows, columns, degree = 9, 12, 3
    angles = 2 * np.pi * np.arange(columns) / columns
    points = np.zeros([rows, columns, 3])
    points[:, :, 0] = np.cos(angles)
    points[:, :, 1] = np.sin(angles)
    points[:, :, 2] = np.linspace(0, 4, rows)[:, None]
    source = tmp_path / "surface.npz"
    np.savez(
        source,
        size=[rows, columns],
        degree=[degree],
        control_points=points,
        knots_0=(np.arange(-degree, rows + 1) / (rows - degree)).clip(0, 1),
        knots_1=np.arange(-degree, columns + degree + 1) / columns,
    )
    _write_bsp_step(source, tmp_path / "surface.stp")
    assert "MANIFOLD_SOLID_BREP" in (tmp_path / "surface.stp").read_text()


def test_surface_export_retries_after_worker_failure_and_cleans_requests(
    export_ui, design_archive, tmp_path, monkeypatch
):
    app, messages, errors = export_ui
    destination = tmp_path / "surfaces"
    monkeypatch.setattr(
        history_export, "choose_save_directory", lambda *args: str(destination)
    )
    start_worker = history_export.start_worker

    def fail(process, request):
        process.start(
            sys.executable, ["-c", "import sys; print('export failure'); sys.exit(2)"]
        )

    monkeypatch.setattr(history_export, "start_worker", fail)
    dialog = export_dialog(design_archive)
    dialog.tabs.setCurrentIndex(1)
    dialog.export.click()
    first_directory = dialog._directory
    wait_for_export(app, dialog)
    assert errors and "export failure" in errors[0]
    assert first_directory.exists()
    assert dialog.tabs.isEnabled() and dialog.export.isEnabled()
    assert not destination.exists()
    monkeypatch.setattr(history_export, "start_worker", start_worker)
    dialog.export.click()
    directory = dialog._directory
    assert directory == first_directory
    wait_for_export(app, dialog)
    assert dialog.result() == QDialog.DialogCode.Accepted
    assert len(messages) == 1 and len(errors) == 1
    assert not directory.exists()
    assert {path.name for path in destination.rglob("*.stl")} == {
        "surface_0.stl",
        "surface_1.stl",
    }


@pytest.mark.parametrize("pitch", [30, 90, -90])
def test_gif_pose_editor(export_ui, design_archive, pitch):
    app, _, _ = export_ui
    dialog = export_dialog(design_archive, {"case": "load_case_1"})
    dialog.show()
    app.processEvents()
    gif = dialog.gif
    try:
        camera = gif.viewport.plotter.camera
        distance = camera.distance
        for field, value in zip(gif.position, (12, -5, 7)):
            assert field.isVisible() and not field.prefix() and not field.suffix()
            field.setValue(value)
        for field, value in zip(gif.angles, (90, pitch, 90)):
            assert field.isVisible() and not field.prefix() and not field.suffix()
            field.setValue(value)
        app.processEvents()
        np.testing.assert_allclose(camera.position, (12, -5, 7))
        np.testing.assert_allclose(
            camera.direction,
            (0, np.cos(np.radians(pitch)), np.sin(np.radians(pitch))),
            atol=1e-12,
        )
        np.testing.assert_allclose(camera.up, (1, 0, 0), atol=1e-12)
        np.testing.assert_allclose(
            [field.value() for field in gif.angles], (90, pitch, 90)
        )
        assert camera.distance == pytest.approx(distance)
        for parallel in (True, False):
            gif.projection.setCurrentIndex(gif.projection.findData(parallel))
            options = gif.options()["camera"]
            assert options["parallel_projection"] is parallel
            np.testing.assert_allclose(options["position"][0], (12, -5, 7))
    finally:
        dialog.reject()


def test_gif_preview_matches_export(export_ui, design_archive, tmp_path, monkeypatch):
    app, messages, errors = export_ui
    output = tmp_path / "history.gif"
    monkeypatch.setattr(
        history_export,
        "choose_save_file",
        lambda *args: SaveFileSelection(output, "gif"),
    )
    dialog = export_dialog(design_archive, {"case": "load_case_1"})
    dialog.show()

    app.processEvents()
    gif = dialog.gif
    plotter = gif.viewport.plotter
    assert gif.error.isHidden(), gif.error.text()
    assert plotter.renderer.axes_widget is not None
    if plotter.iren is not None:
        assert plotter.renderer.axes_enabled
    assert not any(
        actor.IsA("vtkCornerAnnotation") or actor.IsA("vtkTextActor")
        for actor in plotter.renderer.GetActors2D()
    )
    gif.resolution_preset.setCurrentIndex(gif.resolution_preset.count() - 1)
    assert gif.pixel_width.isVisible() and gif.pixel_height.isVisible()
    gif.pixel_width.setValue(120)
    gif.pixel_height.setValue(180)
    assert gif.options()["window_size"] == (120, 180)
    app.processEvents()
    assert abs(gif.viewport.width() - gif.viewport.height() * 2 / 3) <= 1

    assert not gif.view_height.isVisible()
    gif.projection.setCurrentIndex(gif.projection.findData(True))
    app.processEvents()
    assert gif.view_height.isVisible()
    gif.view_height.setValue(30)
    assert gif.options()["camera"]["parallel_scale"] == 15
    direction = plotter.camera.direction
    gif.fit_button.click()
    app.processEvents()
    assert gif.view_height.value() > 0 and gif.view_height.value() != 30
    assert gif.view_height.value() == pytest.approx(2 * plotter.camera.parallel_scale)
    np.testing.assert_allclose(plotter.camera.direction, direction)
    last_points = plotter.actors["deformation-mesh"].mapper.dataset.points.copy()
    initial_pose = gif.options()["camera"]["position"]
    initial_angles = [field.value() for field in gif.angles]
    if plotter.iren is None:  # Offscreen VTK has no mouse interactor.
        plotter.camera.azimuth = 43
    else:
        from PySide6.QtCore import QPoint, Qt
        from PySide6.QtTest import QTest

        center = plotter.rect().center()
        end = center + QPoint(49, 22)
        QTest.mousePress(plotter, Qt.MouseButton.LeftButton, pos=center)
        QTest.mouseMove(plotter, end, delay=20)
        app.processEvents()
        assert [field.value() for field in gif.angles] != initial_angles
        np.testing.assert_allclose(
            [field.value() for field in gif.position],
            plotter.camera.position,
            atol=1e-6,
        )
        QTest.mouseRelease(plotter, Qt.MouseButton.LeftButton, pos=end)
    assert gif.options()["camera"]["position"] != initial_pose
    plotter.camera.zoom(1.2)
    camera = gif.options()["camera"]
    gif.last.setValue(1)
    app.processEvents()
    assert not np.array_equal(
        plotter.actors["deformation-mesh"].mapper.dataset.points, last_points
    )
    for key, value in gif.options()["camera"].items():
        np.testing.assert_allclose(value, camera[key])
    gif.last.setValue(2)
    monkeypatch.setattr(
        history_export.QColorDialog, "getColor", lambda *args: QColor("#e6c888")
    )
    gif.background.click()
    app.processEvents()
    for key, value in gif.options()["camera"].items():
        np.testing.assert_allclose(value, camera[key])
    from morphopt.postprocess.visualization import history_frames

    frames = history_frames(
        gif.archive,
        range(2, 3),
        mode="deformation",
        target={"case": "load_case_1"},
        camera=camera,
        window_size=(120, 180),
        style=gif.style,
    )
    (last_preview,) = frames
    np.testing.assert_array_equal(last_preview[-1, 0], [230, 200, 136])
    dialog.export.click()
    directory = dialog._directory
    wait_for_export(app, dialog)
    assert not errors, errors
    assert messages == [tr("ui.history_export.completed", path=str(output))]
    with Image.open(output) as animation:
        assert animation.size == (120, 180)
        assert animation.n_frames == 2
        for index in range(animation.n_frames):
            animation.seek(index)
            frame = np.asarray(animation.convert("RGB"), dtype=float)
            np.testing.assert_allclose(frame[-1, 0], last_preview[-1, 0], atol=2)
        assert np.abs(frame - last_preview).mean() < 2
    assert not directory.exists()


def test_cancelling_gif_removes_partial_file_and_preserves_existing_output(
    export_ui, design_archive, tmp_path, monkeypatch
):
    app, messages, errors = export_ui
    output = tmp_path / "history.gif"
    output.write_bytes(b"existing animation")
    partial = output.with_name(".history.partial.gif")
    monkeypatch.setattr(
        history_export,
        "choose_save_file",
        lambda *args: SaveFileSelection(output, "gif"),
    )
    monkeypatch.setattr(
        history_export,
        "start_worker",
        lambda process, request: process.start(
            sys.executable, ["-c", "import time; time.sleep(30)"]
        ),
    )
    dialog = export_dialog(design_archive, {"case": "load_case_1"})
    dialog.export.click()
    directory = dialog._directory
    assert dialog._process.waitForStarted(1000)
    partial.write_bytes(b"incomplete animation")
    dialog.reject()
    app.processEvents()
    assert dialog._process.state() == QProcess.ProcessState.NotRunning
    assert not dialog._active
    assert not directory.exists() and not partial.exists()
    assert output.read_bytes() == b"existing animation"
    assert not messages and not errors


def test_abaqus_export_uses_selected_iteration_and_case(
    export_ui, design_archive, tmp_path, monkeypatch
):
    app, messages, errors = export_ui
    output = tmp_path / "case.inp"
    monkeypatch.setattr(
        history_export,
        "choose_save_file",
        lambda *args: SaveFileSelection(output, "inp"),
    )
    dialog = export_dialog(design_archive)
    dialog.tabs.setCurrentIndex(2)
    assert dialog.inp_case.currentText() == "load_case_1"
    dialog.inp_step.setCurrentIndex(0)
    dialog.nlgeom.setChecked(False)
    dialog.export.click()
    wait_for_export(app, dialog)
    assert not errors, errors
    deck = output.read_text().lower()
    assert "*node" in deck and "*element" in deck and "*static" in deck
    assert "*end step" in deck and "nlgeom=yes" not in deck


def test_mesh_export_without_case_result(
    export_ui, design_archive, tmp_path, monkeypatch
):
    app, _, errors = export_ui
    for case in ("load_case_1", "load_case_2"):
        design_archive.fea_result_path(case, 2).unlink()
    output = tmp_path / "mesh.inp"
    monkeypatch.setattr(
        history_export,
        "choose_save_file",
        lambda *args: SaveFileSelection(output, "inp"),
    )
    dialog = export_dialog(design_archive)
    dialog.tabs.setCurrentIndex(2)
    assert not dialog.export.isEnabled()
    dialog.inp_kind.setCurrentIndex(dialog.inp_kind.findData("parts"))
    assert dialog.export.isEnabled()
    assert not dialog.inp_form.isRowVisible(dialog.inp_case)
    dialog.export.click()
    wait_for_export(app, dialog)
    assert not errors, errors
    deck = output.read_text().lower()
    assert (
        "*part" in deck
        and "*node" in deck
        and "*element" in deck
        and "*end part" in deck
    )
    assert "*step" not in deck


@pytest.mark.parametrize("kind", ["design", "deformation"])
def test_gif_uses_the_supplied_current_view_without_target_selectors(
    export_ui, design_archive, kind
):
    target = (
        {"category": "Part", "name": "actuator", "view": "all"}
        if kind == "design"
        else {"case": "load_case_1"}
    )
    dialog = export_dialog(design_archive, target)
    try:
        gif = dialog.gif
        assert not hasattr(gif, "source")
        assert not hasattr(gif, "view")
        assert gif.mode == kind
        assert gif.target == target
        assert gif.target is not target
        request = gif.options()
        assert request["mode"] == kind
        assert request["target"] == target
    finally:
        dialog.reject()
