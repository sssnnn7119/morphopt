"""Focused result-view tests for per-surface and control-net rendering."""

import numpy as np
import pytest
import pyvista as pv
from morphopt.postprocess.visualization import (
    add_design_component,
    design_view_options,
)
from PySide6.QtGui import QTextCursor
from PySide6.QtWidgets import QApplication


@pytest.fixture
def log_view(tmp_path):
    from morphopt.ui.application.results import ResultSession
    from morphopt.ui.widgets.observation_pages import LogsPage

    app = QApplication.instance() or QApplication([])
    logs = tmp_path / "log"
    logs.mkdir()
    path = logs / "morphopt.log"
    path.write_text(
        "".join(f"entry {index}: " + "details " * 40 + "\n" for index in range(200)),
        encoding="utf-8",
    )
    results = ResultSession()
    results.bind(str(tmp_path))
    page = LogsPage()
    page.resize(800, 400)
    page.show()
    page.refresh(results)
    app.processEvents()
    try:
        yield page, path, results
    finally:
        page.close()
        page.deleteLater()
        app.processEvents()


def append_log(page, path, results, content="new entry\n"):
    with path.open("a", encoding="utf-8") as stream:
        stream.write(content)
    page.refresh(results)


def test_log_auto_scroll_can_be_disabled_for_reading(log_view):
    page, path, results = log_view
    scroll = page.text.verticalScrollBar()
    assert scroll.maximum() > 0
    assert scroll.value() == scroll.maximum()
    page.follow.setChecked(False)
    scroll.setValue(0)
    append_log(page, path, results)
    assert scroll.value() == 0
    assert page.text.toPlainText().endswith("new entry\n")
    page.follow.setChecked(True)
    assert scroll.value() == scroll.maximum()


def test_log_updates_hold_the_reading_position_until_user_returns_to_bottom(log_view):
    page, path, results = log_view
    scroll = page.text.verticalScrollBar()
    scroll.setValue(scroll.maximum() // 2)
    position = scroll.value()
    visible = page.text.firstVisibleBlock().text()
    page.refresh(results)
    assert scroll.value() == position
    for _ in range(3):
        append_log(page, path, results)
        assert page.follow.isChecked()
        assert scroll.value() == position
        assert page.text.firstVisibleBlock().text() == visible
    scroll.setValue(scroll.maximum())
    append_log(page, path, results)
    assert scroll.value() == scroll.maximum()


def test_log_updates_preserve_selection_even_at_the_bottom(log_view):
    page, path, results = log_view
    cursor = QTextCursor(page.text.document().lastBlock().previous())
    cursor.movePosition(
        QTextCursor.MoveOperation.EndOfBlock, QTextCursor.MoveMode.KeepAnchor
    )
    page.text.setTextCursor(cursor)
    selected = page.text.textCursor().selectedText()
    assert selected
    scroll = page.text.verticalScrollBar()
    scroll.setValue(scroll.maximum())
    position = scroll.value()
    append_log(page, path, results)
    assert scroll.value() == position < scroll.maximum()
    assert page.text.textCursor().selectedText() == selected


def test_log_updates_do_not_move_a_dragged_scrollbar(log_view):
    page, path, results = log_view
    scroll = page.text.verticalScrollBar()
    position = scroll.value()
    scroll.setSliderDown(True)
    try:
        append_log(page, path, results)
        assert scroll.value() == position < scroll.maximum()
    finally:
        scroll.setSliderDown(False)


def test_log_trimming_preserves_the_visible_text_and_horizontal_position(log_view):
    page, path, results = log_view
    page.text.setMaximumBlockCount(50)
    scroll = page.text.verticalScrollBar()
    scroll.setValue(scroll.maximum() // 2)
    visible = page.text.firstVisibleBlock().text()
    horizontal = page.text.horizontalScrollBar()
    horizontal.setValue(horizontal.maximum() // 2)
    horizontal_position = horizontal.value()
    assert horizontal_position > 0
    append_log(page, path, results, "new entry\n" * 10)
    assert page.text.blockCount() == 50
    assert page.text.firstVisibleBlock().text() == visible
    assert horizontal.value() == horizontal_position


@pytest.fixture
def saved_boundary(tmp_path):
    from morphopt.postprocess.snapshots import SavedComponent

    files = {}
    for index in range(2):
        for name, mesh in (
            (f"surface_{index}", pv.Plane()),
            (f"net_{index}", pv.Line()),
        ):
            files[name] = tmp_path / f"{name}.vtp"
            mesh.save(files[name])
    return SavedComponent("Part", "boundary", "BoundaryPart", files)


def test_boundary_view_options_include_each_surface_and_control_net(saved_boundary):
    keys = [view.key for view in design_view_options(saved_boundary)]
    assert keys == [
        "all",
        "surface:0",
        "surface:0:control-net",
        "surface:1",
        "surface:1:control-net",
    ]


def test_control_net_is_rendered_as_overlay_actors(saved_boundary):
    component = saved_boundary
    view = next(view for view in design_view_options(component) if view.control_net)
    plotter = pv.Plotter(off_screen=True, window_size=(300, 300))
    try:
        add_design_component(
            plotter,
            component,
            geometry_color="#3f9fd6",
            ambient=0.2,
            diffuse=0.8,
            specular=0.1,
            specular_power=20.0,
            boundary_shell_opacity=0.35,
            view=view,
        )
        names = {str(name) for name in plotter.actors}
        prefix = f"boundary:{id(component)}:surface-0"
        assert f"{prefix}:control-net" in names
        assert f"{prefix}:control-points" in names
        assert "surface-0" in names
    finally:
        plotter.close()


def test_history_cache_revisits_frames_and_evicts_by_mesh_size(monkeypatch):
    from morphopt.constants import CONSTANT
    from morphopt.ui.widgets.observation_pages import HistorySceneCache

    points = pv.Sphere().points.copy()

    class Viewport:
        def __init__(self):
            self.plotter = pv.Plotter(off_screen=True)

        def rebuild(self, draw):
            self.plotter.clear()
            draw(self.plotter)

    first, second = Viewport(), Viewport()
    loads = []

    def show(viewport, i):
        def draw(scene):
            loads.append(i)
            mesh = pv.Sphere()
            mesh.points = points + i
            mesh.point_data["value"] = mesh.points[:, 0].copy()
            scene.add_mesh(mesh, name="shape", scalars="value")
            return True

        cache.show(viewport, (i,), draw)
        plotter = viewport.plotter
        actor = plotter.actors["shape"]
        assert np.allclose(actor.mapper.dataset.points, points + i)
        assert np.allclose(actor.mapper.dataset["value"], points[:, 0] + i)
        assert actor.mapper.scalar_visibility
        assert any(a.IsA("vtkScalarBarActor") for a in plotter.actors.values())

    try:
        cache = HistorySceneCache()
        show(first, 1)
        monkeypatch.setattr(
            CONSTANT.UI.OBSERVER, "PREVIEW_CACHE_BYTES", 2 * cache._mesh_bytes
        )
        show(second, 2)
        show(first, 1)
        show(first, 3)
        show(first, 1)
        show(second, 4)
        show(second, 2)
        assert loads == [1, 2, 3, 4, 2]
        cache.clear(second)
        show(second, 2)
        assert loads[-2:] == [2, 2]
    finally:
        first.plotter.close()
        second.plotter.close()


def test_layers_keep_visibility_and_appearance_but_refresh_result_metadata():
    from morphopt.ui.widgets.scene_layers import SceneLayers, layer_style
    from PySide6.QtCore import Qt

    _app = QApplication.instance() or QApplication([])
    controls = SceneLayers()
    original = layer_style("case_a", "surface", "#567890")
    controls.set_layers([("case_a", "A", original | {"iteration": 1})])
    controls.opacity.setValue(0.4)
    controls.tree.topLevelItem(0).setCheckState(0, Qt.CheckState.Unchecked)
    controls.set_layers([("case_b", "B", layer_style("case_b", "surface", "#112233"))])
    controls.set_layers([("case_a", "A", original | {"iteration": 2})])
    assert controls.styles["case_a"]["opacity"] == 0.4
    assert not controls.styles["case_a"]["visible"]
    assert controls.styles["case_a"]["iteration"] == 2
    controls.reset()
    assert controls.styles == {}
    controls.deleteLater()


def test_boundary_layers_draw_independent_surface_mesh_and_controls(saved_boundary):
    from morphopt.ui.widgets.scene_layers import layer_style

    plotter = pv.Plotter(off_screen=True)
    layers = {
        "outer": layer_style("surface_0", "surface", "#567890", opacity=0.3),
        "mesh": layer_style("surface_1", "wireframe", "#ff0000"),
        "controls": layer_style("net_1", "control-net", "#00ff00"),
        "hidden": layer_style("surface_1", "surface", "#112233", visible=False),
    }
    try:
        add_design_component(
            plotter,
            saved_boundary,
            geometry_color="white",
            ambient=0.2,
            diffuse=0.8,
            specular=0.1,
            specular_power=20.0,
            boundary_shell_opacity=0.3,
            layers=layers,
        )
        assert set(plotter.actors) == {"outer", "mesh", "controls", "controls:points"}
        assert plotter.actors["outer"].prop.opacity == pytest.approx(0.3)
        assert not plotter.actors["outer"].prop.show_edges
        assert plotter.actors["mesh"].prop.style == "Wireframe"
        assert plotter.actors["controls:points"].mapper.dataset.n_points > 0
    finally:
        plotter.close()


def test_load_cases_overlay_with_shared_contour_range_and_independent_opacity():
    from morphopt.postprocess.visualization import add_result_layers
    from morphopt.ui.widgets.scene_layers import layer_style

    plotter = pv.Plotter(off_screen=True)
    first, second = pv.Sphere(), pv.Sphere(center=(2, 0, 0))
    scene = [
        (
            "a",
            {"part": first},
            {"part": np.full(first.n_points, 1.0)},
            layer_style("a", "surface", "blue", opacity=0.4),
        ),
        (
            "b",
            {"part": second},
            {"part": np.full(second.n_points, 3.0)},
            layer_style("b", "surface", "red", opacity=0.8),
        ),
    ]
    try:
        add_result_layers(
            plotter,
            scene,
            "U",
            colormap="viridis",
            text_color="white",
            nan_color="gray",
            minimum_span=1e-12,
        )
        assert plotter.actors["a/part"].prop.opacity == pytest.approx(0.4)
        assert plotter.actors["b/part"].prop.opacity == pytest.approx(0.8)
        for key in ("a/part", "b/part"):
            assert plotter.actors[key].mapper.scalar_range == (1.0, 3.0)
        assert (
            sum(actor.IsA("vtkScalarBarActor") for actor in plotter.actors.values())
            == 1
        )
    finally:
        plotter.close()


def test_boundary_presets_update_layers_and_manual_edits_select_custom(
    saved_boundary, monkeypatch
):
    from morphopt.ui.theme import theme_manager
    from morphopt.ui.widgets import scene_layers
    from morphopt.ui.widgets.observation_pages import UpdatableStructurePage
    from PySide6.QtCore import Qt
    from PySide6.QtGui import QColor

    app = QApplication.instance() or QApplication([])
    page = UpdatableStructurePage()
    try:
        page._component = saved_boundary
        page._sync_layers()
        controls = page.controls
        combo = controls.preset
        assert [combo.itemData(index) for index in range(combo.count())] == [
            "all",
            "surface:0",
            "surface:0:control-net",
            "surface:1",
            "surface:1:control-net",
            "custom",
        ]
        assert combo.currentData() == "all"
        overview = controls.styles
        assert (
            controls.opacity.value()
            == theme_manager.palette.viewer.geometry.boundary_shell_opacity
        )
        assert {
            style["mesh_key"] for style in controls.styles.values() if style["visible"]
        } == {"surface_0", "surface_1"}
        combo.setCurrentIndex(combo.findData("surface:1"))
        visible = [style for style in controls.styles.values() if style["visible"]]
        assert len(visible) == 1 and visible[0]["mesh_key"] == "surface_1"
        assert visible[0]["opacity"] == 1.0 and not visible[0]["edges"]
        assert controls.tree.currentItem() is controls.tree.topLevelItem(3)
        controls.opacity.setValue(0.6)
        assert combo.currentData() == "custom"
        page._sync_layers()  # Refreshing the same component must retain custom state.
        assert combo.currentData() == "custom"
        assert controls.styles["Part/boundary/surface_1"]["opacity"] == 0.6
        combo.setCurrentIndex(combo.findData("surface:0:control-net"))
        assert {key for key, style in controls.styles.items() if style["visible"]} == {
            "Part/boundary/surface_0",
            "Part/boundary/net_0",
        }
        assert controls.tree.currentItem() is controls.tree.topLevelItem(2)
        control_net = controls.styles
        assert control_net["Part/boundary/surface_0"]["opacity"] == 1.0
        controls.line_width.setValue(4.0)
        controls.point_size.setValue(10.0)
        monkeypatch.setattr(
            scene_layers.QColorDialog, "getColor", lambda *args: QColor("#ff0000")
        )
        controls.color.click()
        assert combo.currentData() == "custom"
        assert controls.styles["Part/boundary/net_0"]["color"] == "#ff0000"
        combo.setCurrentIndex(combo.findData("all"))
        assert controls.styles == overview
        assert (
            controls.opacity.value() == overview["Part/boundary/surface_0"]["opacity"]
        )
        controls.lighting.setChecked(False)
        controls.opacity.setValue(0.15)
        combo.setCurrentIndex(combo.findData("surface:0:control-net"))
        assert controls.styles == control_net
        assert (
            controls.line_width.value()
            == control_net["Part/boundary/net_0"]["line_width"]
        )
        assert (
            controls.point_size.value()
            == control_net["Part/boundary/net_0"]["point_size"]
        )
        combo.setCurrentIndex(combo.findData("surface:0"))
        assert controls.opacity.value() == 1.0
        assert controls.lighting.isChecked()
        assert {key for key, style in controls.styles.items() if style["visible"]} == {
            "Part/boundary/surface_0",
        }
        plotter = page.viewport.plotter
        add_design_component(
            plotter,
            saved_boundary,
            geometry_color="white",
            ambient=0.2,
            diffuse=0.8,
            specular=0.1,
            specular_power=20.0,
            boundary_shell_opacity=0.3,
            layers=controls.styles,
        )
        assert set(plotter.actors) == {"Part/boundary/surface_0"}
        assert not plotter.actors["Part/boundary/surface_0"].prop.show_edges
        assert plotter.actors["Part/boundary/surface_0"].prop.opacity == 1.0
        controls.tree.topLevelItem(1).setCheckState(0, Qt.CheckState.Checked)
        assert combo.currentData() == "custom"
        page.apply_language()
        assert combo.currentData() == "custom"
        assert controls.tree.topLevelItem(1).checkState(0) == Qt.CheckState.Checked
    finally:
        page.viewport.close()
        page.close()
        page.deleteLater()
        app.processEvents()


def test_preset_and_custom_settings_are_retained_per_component(saved_boundary):
    from dataclasses import replace

    from morphopt.ui.widgets.observation_pages import UpdatableStructurePage

    app = QApplication.instance() or QApplication([])
    page = UpdatableStructurePage()
    try:
        page._component = saved_boundary
        page._sync_layers()
        controls = page.controls
        controls.preset.setCurrentIndex(controls.preset.findData("surface:1"))
        controls.opacity.setValue(0.4)
        page._component = replace(saved_boundary, name="second")
        page._sync_layers()
        assert controls.preset.currentData() == "all"
        controls.preset.setCurrentIndex(
            controls.preset.findData("surface:0:control-net")
        )
        page._component = saved_boundary
        page._sync_layers()
        assert controls.preset.currentData() == "custom"
        assert controls.styles["Part/boundary/surface_1"]["opacity"] == 0.4
        page._component = replace(saved_boundary, name="second")
        page._sync_layers()
        assert controls.preset.currentData() == "surface:0:control-net"
        controls.reset()
        assert controls.preset.isHidden()
    finally:
        page.viewport.close()
        page.close()
        page.deleteLater()
        app.processEvents()
