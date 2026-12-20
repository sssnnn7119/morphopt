"""Qt controls for Part/Assembly preview; geometry and rendering are delegated."""

from __future__ import annotations

from copy import deepcopy

from PySide6.QtCore import QEvent, QObject, QSignalBlocker, Qt, QTimer, Signal
from PySide6.QtWidgets import (
    QCheckBox,
    QComboBox,
    QHBoxLayout,
    QLabel,
    QSlider,
    QVBoxLayout,
    QWidget,
)

from ..application.part_mesh import symmetry_updates
from ..i18n import tr
from ..model.problem import PartNode, ProblemDefinition
from ..presentation.labels import part_title_text
from ..refresh import RefreshContext
from ..theme import theme_manager
from ..visualization.geometry import PreviewGeometry
from ..visualization.loads import LoadPreviewVisitor
from ..visualization.rendering import apply_plotter_theme
from ..visualization.scene import FaceSelection, LoadScene
from .preview_renderer import PreviewRenderer
from .viewport import PlotViewport


def _qt_to_vtk_position(
    x: float, y: float, widget_size, render_size
) -> tuple[int, int]:
    """Convert widget-local logical pixels to render-window device pixels.

    Args:
        x (float): Horizontal display coordinate in the input coordinate system.
        y (float): Vertical display coordinate in the input coordinate system.
        widget_size: Qt widget dimensions in logical display pixels.
        render_size: Render-window dimensions in physical pixels.

    Returns:
        tuple[int, int]: Convert widget-local logical pixels to render-window device pixels.
    """
    width, height = widget_size
    render_width, render_height = render_size
    return (
        round(x * render_width / max(1, width)),
        render_height - 1 - round(y * render_height / max(1, height)),
    )


class _FaceClickFilter(QObject):
    """Capture Qt click coordinates before interactor-style event processing."""

    def __init__(self, widget: QWidget, plotter, renderer: PreviewRenderer):
        """Initialize _FaceClickFilter and its configuration state.

        Args:
            widget (QWidget): Qt widget being configured or inspected.
            plotter: PyVista plotter receiving the scene; None creates a new plotter.
            renderer (PreviewRenderer): Renderer owning the current preview actors.
        """
        super().__init__(widget)
        self.widget = widget
        self.plotter = plotter
        self.renderer = renderer
        self._press = None
        self._dragged = False
        widget.installEventFilter(self)

    def eventFilter(self, watched, event) -> bool:
        """Handle relevant input events before the receiving Qt object processes them.

        Args:
            watched: Qt object receiving the filtered event.
            event: Qt event delivered to this widget or event filter.

        Returns:
            bool: Handle relevant input events before the receiving Qt object processes them.
        """
        kind = event.type()
        if (
            kind == QEvent.Type.MouseButtonPress
            and event.button() == Qt.MouseButton.LeftButton
        ):
            self._press = event.position()
            self._dragged = False
        elif (
            kind in (QEvent.Type.MouseMove, QEvent.Type.MouseButtonRelease)
            and self._press is not None
        ):
            delta = event.position() - self._press
            threshold = theme_manager.palette.viewer.geometry.pick_drag_distance
            self._dragged |= delta.x() ** 2 + delta.y() ** 2 > threshold**2
            if (
                kind == QEvent.Type.MouseButtonRelease
                and event.button() == Qt.MouseButton.LeftButton
            ):
                self._press = None
                if not self._dragged:
                    position = event.position()
                    x, y = _qt_to_vtk_position(
                        position.x(),
                        position.y(),
                        (self.widget.width(), self.widget.height()),
                        self.plotter.render_window.GetSize(),
                    )
                    # Finish the normal camera interaction before picking.
                    QTimer.singleShot(0, self, lambda: self.renderer.pick_face(x, y))
        elif kind == QEvent.Type.Leave:
            self._press = None
        return False


class PreviewViewer(QWidget):
    """Display the current definition geometry and loads using a shared camera viewport."""

    geometryChanged = Signal()

    def __init__(
        self,
        parent=None,
        *,
        geometry: PreviewGeometry | None = None,
        loads: LoadPreviewVisitor | None = None,
    ):
        """Initialize PreviewViewer and its configuration state.

        Args:
            parent: Parent Qt widget; None creates a top-level widget.
            geometry (PreviewGeometry | None): Geometry description or geometry collection processed
                by this interface.
            loads (LoadPreviewVisitor | None): Prepared load-glyph scene associated with the current
                geometry.
        """
        super().__init__(parent)
        outer = QVBoxLayout(self)
        outer.setContentsMargins(*theme_manager.palette.layout.zero_margins)

        bar = QHBoxLayout()
        self._lbl_view = QLabel(tr("ui.widgets.viewer.view"))
        bar.addWidget(self._lbl_view)
        self.view_combo = QComboBox()
        self.view_combo.addItem(tr("ui.widgets.viewer.part"), "part")
        self.view_combo.addItem(tr("ui.widgets.viewer.assembly"), "assembly")
        self.view_combo.setCurrentIndex(1)
        self.view_combo.currentIndexChanged.connect(self._on_view_changed)
        bar.addWidget(self.view_combo)

        self._lbl_part = QLabel(tr("ui.widgets.viewer.part_2eacf781"))
        bar.addWidget(self._lbl_part)
        self.part_combo = QComboBox()
        self.part_combo.currentIndexChanged.connect(self._on_part_changed)
        bar.addWidget(self.part_combo)

        self._lbl_step = QLabel(tr("ui.widgets.viewer.step"))
        bar.addWidget(self._lbl_step)
        self.step_combo = QComboBox()
        self.step_combo.currentIndexChanged.connect(self._on_step_changed)
        bar.addWidget(self.step_combo)
        bar.addStretch(1)
        outer.addLayout(bar)

        section_bar = QHBoxLayout()
        self.section_enabled = QCheckBox(tr("ui.widgets.viewer.section"))
        section_bar.addWidget(self.section_enabled)
        self.section_axis = QComboBox()
        for axis in "XYZ":
            self.section_axis.addItem(axis)
        section_bar.addWidget(self.section_axis)
        self.section_slider = QSlider(Qt.Orientation.Horizontal)
        self.section_slider.setRange(0, 1000)
        self.section_slider.setValue(500)
        self.section_slider.setToolTip(tr("ui.widgets.viewer.section_position"))
        section_bar.addWidget(self.section_slider, 1)
        self.section_reverse = QCheckBox(tr("ui.widgets.viewer.section_reverse"))
        section_bar.addWidget(self.section_reverse)
        self.section_coordinate = QLabel()
        section_bar.addWidget(self.section_coordinate)
        outer.addLayout(section_bar)
        for control in (self.section_axis, self.section_slider, self.section_reverse):
            control.setEnabled(False)

        self.host = PlotViewport(self)
        self.host.viewChanged.connect(self._redraw_loads)
        outer.addWidget(self.host, 1)
        self._picked_face: FaceSelection | None = None
        self._set_selection: tuple[PartNode, str, str] | None = None
        self.face_info = QLabel(tr("ui.widgets.viewer.pick_face_hint"))
        self.face_info.setWordWrap(True)
        self.face_info.setTextFormat(Qt.TextFormat.PlainText)
        self.face_info.setTextInteractionFlags(
            Qt.TextInteractionFlag.TextSelectableByMouse
        )
        outer.addWidget(self.face_info)

        self._selected_step: str | None = None
        self._problem: ProblemDefinition | None = None
        self._symmetries: list[dict] = []
        self._language_pending = False
        self._theme_pending = False
        self._render_pending = False
        self._pending_reset_camera = False
        self.geometry = geometry or PreviewGeometry()
        self.loads = loads or LoadPreviewVisitor()
        self.renderer = PreviewRenderer(
            self.host.plotter,
            on_face_picked=self._show_picked_face,
            track_mouse_events=not isinstance(self.host.plotter, QWidget),
        )
        self._face_click_filter = (
            _FaceClickFilter(self.host.plotter, self.host.plotter, self.renderer)
            if isinstance(self.host.plotter, QWidget)
            else None
        )
        self.section_enabled.toggled.connect(self._section_changed)
        self.section_axis.currentIndexChanged.connect(self._section_changed)
        self.section_slider.valueChanged.connect(self._section_changed)
        self.section_reverse.toggled.connect(self._section_changed)
        self._sync_view_controls()

    def _section_changed(self, *_args) -> None:
        enabled = self.section_enabled.isChecked()
        for control in (self.section_axis, self.section_slider, self.section_reverse):
            control.setEnabled(enabled)
        self.renderer.set_section(
            enabled,
            self.section_axis.currentIndex(),
            self.section_slider.value() / self.section_slider.maximum(),
            self.section_reverse.isChecked(),
            render=self.isVisible(),
        )
        self._update_section_coordinate()

    def _update_section_coordinate(self) -> None:
        position = self.renderer.section_position
        self.section_coordinate.setText(
            ""
            if position is None
            else f"{self.section_axis.currentText()} = {position:.5g}"
        )

    def _show_picked_face(self, selection: FaceSelection | None) -> None:
        if selection is None and self.renderer.has_set_selection:
            self._show_set_info()
            return
        self._set_selection = None
        self._picked_face = selection
        if selection is None:
            text = tr("ui.widgets.viewer.pick_face_hint")
        else:
            text = tr(
                "ui.widgets.viewer.picked_face",
                part=selection.part_name,
                surfaces=", ".join(selection.surface_names),
            )
            if selection.instance_name is not None:
                text += tr(
                    "ui.widgets.viewer.picked_instance",
                    instance=selection.instance_name,
                )
        self.face_info.setText(text)

    def _show_set_info(self) -> None:
        if self._set_selection is not None:
            part, kind, name = self._set_selection
            self.face_info.setText(
                tr(
                    f"ui.part_sets.selected_{kind}",
                    part=part.name,
                    name=name,
                )
            )

    def show_part_set(self, part: PartNode, kind: str, name: str) -> None:
        """Show a named set in its owning Part's local view.

        Args:
            part (PartNode): Part whose geometry, mesh, or named sets are processed.
            kind (str): Registered category or provider identifier used to dispatch the operation.
            name (str): Name identifying the item in its owning collection.
        """
        if self._problem is None:
            return
        if name and (
            self.view_combo.currentData() != "part"
            or self.part_combo.currentData() is not part
        ):
            self._set_selection = None
            with QSignalBlocker(self.view_combo):
                self.view_combo.setCurrentIndex(self.view_combo.findData("part"))
            self._sync_part_combo(part)
            self._sync_view_controls()
            self._rebuild_all(reset_camera=True)
        if self._render_pending:
            self._set_selection = (part, kind, name) if name else None
            return
        self._draw_part_set(part, kind, name)

    def _draw_part_set(self, part: PartNode, kind: str, name: str) -> None:
        self.renderer.clear_set_selection(render=False)
        self.renderer.clear_face_selection(render=False)
        if (
            not name
            or part not in self._problem.parts()
            or self.view_combo.currentData() != "part"
            or self.part_combo.currentData() is not part
        ):
            self.host.plotter.render()
            return
        try:
            mesh = self.geometry.mesh_for_set(part, kind, name)
            self.renderer.highlight_set([mesh], nodes=kind == "nodes")
            self._set_selection = (part, kind, name)
            self._show_set_info()
        except Exception as exc:
            self.host.plotter.render()
            self.face_info.setText(tr("ui.part_sets.highlight_failed", error=exc))

    def set_problem(self, problem: ProblemDefinition) -> None:
        """Bind the current definition and synchronize the available selections.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
        """
        reset_camera = problem is not self._problem
        if reset_camera:
            self._selected_step = None
            self._set_selection = None
        self._problem = problem
        self._symmetries = deepcopy(symmetry_updates(problem))
        self._rebuild_all(reset_camera=reset_camera)

    def refresh_ui(self, context: RefreshContext) -> None:
        """Synchronize the view with the committed definition and refresh context.

        Args:
            context (RefreshContext): Committed definition, active selection, and domain-change
                flags for this UI refresh.
        """
        if context.restoring:
            self._problem = context.problem
            self._symmetries = deepcopy(symmetry_updates(context.problem))
            self._rebuild_all(reset_camera=False)
        elif (
            context.problem is not self._problem
            or context.geometry_changed
            or symmetry_updates(context.problem) != self._symmetries
        ):
            self.set_problem(context.problem)
        elif context.loads_changed:
            self._sync_step_combo()
            self._redraw_loads()

    def apply_language(self) -> None:
        """Re-apply the viewer's static texts in place (keeps the viewport)."""
        self._lbl_view.setText(tr("ui.widgets.viewer.view"))
        self._lbl_part.setText(tr("ui.widgets.viewer.part_2eacf781"))
        self._lbl_step.setText(tr("ui.widgets.viewer.step"))
        self.section_enabled.setText(tr("ui.widgets.viewer.section"))
        self.section_reverse.setText(tr("ui.widgets.viewer.section_reverse"))
        self.section_slider.setToolTip(tr("ui.widgets.viewer.section_position"))
        self._show_picked_face(self._picked_face)
        # Keep whichever load step is selected while re-localizing the combo.
        # Signals are blocked so a hidden viewer is not forced to re-render
        # (rendering a backgrounded viewport is what used to blacken the
        # observer's GL pages during a language switch).
        current_part = self.part_combo.currentData()
        self._sync_part_combo(current_part)
        current_view = self.view_combo.currentData()
        self.view_combo.blockSignals(True)
        self.view_combo.clear()
        self.view_combo.addItem(tr("ui.widgets.viewer.part"), "part")
        self.view_combo.addItem(tr("ui.widgets.viewer.assembly"), "assembly")
        self._select_combo_data(self.view_combo, current_view)
        self.view_combo.blockSignals(False)
        self._sync_step_combo()
        self._sync_view_controls()
        self._language_pending = True
        self._refresh_load_language()

    def apply_theme(self) -> None:
        """Rebuild theme-colored actors while preserving the current camera."""
        if not self.isVisible():
            self._theme_pending = True
            return
        self._theme_pending = False
        if self._problem is None:
            apply_plotter_theme(self.host.plotter)
            self.host.plotter.render()
            return
        self._rebuild_all(reset_camera=False)

    def showEvent(self, event) -> None:
        """Refresh deferred content when the widget becomes visible.

        Args:
            event: Qt event delivered to this widget or event filter.
        """
        super().showEvent(event)
        # Exposing the native GL window needs a redraw even without new data.
        QTimer.singleShot(0, self._render_pending_view)

    def _render_pending_view(self) -> None:
        if not self.isVisible():
            return
        rebuilt = False
        if self._render_pending:
            reset_camera = self._pending_reset_camera
            self._render_pending = False
            self._pending_reset_camera = False
            self._rebuild_all(reset_camera=reset_camera)
            rebuilt = True
            if self._problem is None:
                apply_plotter_theme(self.host.plotter)
                self.host.plotter.render()
        if self._language_pending:
            self._refresh_load_language()
        if self._theme_pending:
            self._theme_pending = False
            if rebuilt:
                return
            if self._problem is None:
                apply_plotter_theme(self.host.plotter)
                self.host.plotter.render()
            else:
                self._rebuild_all(reset_camera=False)
        elif not rebuilt:
            self.host.plotter.render()

    def _refresh_load_language(self) -> None:
        if self._language_pending and self.isVisible():
            self._redraw_loads()
            self._language_pending = False

    def _on_view_changed(self, *_args) -> None:
        if self.view_combo.currentData() != "part":
            self._set_selection = None
            self.renderer.clear_set_selection(render=False)
        self._sync_view_controls()
        self._rebuild_all(reset_camera=True)

    def _on_part_changed(self, *_args) -> None:
        if self.view_combo.currentData() == "part":
            self._rebuild_all(reset_camera=True)

    def _on_step_changed(self, *_args) -> None:
        self._selected_step = self.step_combo.currentData()
        self._redraw_loads()

    def _sync_view_controls(self) -> None:
        part_view = self.view_combo.currentData() == "part"
        self._lbl_part.setVisible(part_view)
        self.part_combo.setVisible(part_view)
        self._lbl_step.setVisible(not part_view)
        self.step_combo.setVisible(not part_view)

    def _sync_part_combo(self, selected: PartNode | None = None) -> None:
        self.part_combo.blockSignals(True)
        self.part_combo.clear()
        if self._problem is not None:
            parts = self._problem.parts()
            for part in parts:
                self.part_combo.addItem(part_title_text(part), part)
            if selected is not None:
                index = next(
                    (
                        i
                        for i, part in enumerate(parts)
                        if part is selected
                        or part.name == getattr(selected, "name", None)
                    ),
                    -1,
                )
                if index >= 0:
                    self.part_combo.setCurrentIndex(index)
        self.part_combo.blockSignals(False)

    def _sync_step_combo(self) -> None:
        steps = self._problem.steps if self._problem is not None else None
        n = len(steps.step_values) if steps is not None else 0
        with QSignalBlocker(self.step_combo):
            self.step_combo.clear()
            self.step_combo.addItem(tr("ui.widgets.viewer.no_load_step"), None)
            for step in steps.step_values if steps is not None else ():
                self.step_combo.addItem(step, step)
            selected = self.step_combo.findData(self._selected_step)
            self.step_combo.setCurrentIndex(
                selected if selected >= 0 else (1 if n else 0)
            )
            self._selected_step = self.step_combo.currentData()

    @staticmethod
    def _select_combo_data(combo: QComboBox, value: object) -> None:
        if value is None:
            return
        index = combo.findData(value)
        if index >= 0:
            combo.setCurrentIndex(index)

    def _rebuild_all(self, *, reset_camera: bool = False) -> None:
        if isinstance(self.host.plotter, QWidget) and not self.isVisible():
            self._render_pending = True
            self._pending_reset_camera |= reset_camera
            return
        reset_camera |= self._pending_reset_camera
        self._render_pending = False
        self._pending_reset_camera = False
        self._sync_part_combo(self.part_combo.currentData())
        self._sync_step_combo()
        if self._problem is None:
            return
        scene = self.geometry.build(
            self._problem, self.view_combo.currentData(), self.part_combo.currentData()
        )
        # Prepare geometry and loads before replacing any actors. Incomplete
        # definitions must not erase a working viewport during data preparation.
        loads = self._load_scene()
        selection = self._set_selection
        assembly_view = self.view_combo.currentData() == "assembly"
        parts = (
            self._problem.parts() if assembly_view else [self.part_combo.currentData()]
        )
        geometry_keys = (
            node
            for part in parts
            if part is not None
            for node in part.iter_nodes()
            if assembly_view or node.kind != "instance"
        )
        # Place screen-sized callouts once, using the final fitted camera.
        with (
            QSignalBlocker(self.host),
            self.host.scene_update(
                reset_camera=reset_camera,
                has_geometry=scene.bounds is not None,
                geometry_keys=geometry_keys,
            ),
        ):
            self.renderer.draw_scene(scene)
            self._update_section_coordinate()
            if getattr(self.host.plotter, "iren", None) is not None:
                self.host.plotter.show_axes()
        self.renderer.draw_loads(loads)
        if selection is not None:
            self._draw_part_set(*selection)

    def _load_scene(self) -> LoadScene | None:
        if self._problem is not None and self.view_combo.currentData() == "assembly":
            return self.loads.build(self.geometry, self._selected_step)
        return None

    def _redraw_loads(self, *_args) -> None:
        if isinstance(self.host.plotter, QWidget) and not self.isVisible():
            self._render_pending = True
            return
        if self._render_pending:
            self._render_pending_view()
            return
        self.renderer.draw_loads(self._load_scene())
