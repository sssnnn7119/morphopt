"""Checkable result layers and shared appearance controls."""

from __future__ import annotations

from copy import deepcopy

from PySide6.QtCore import Qt, Signal
from PySide6.QtGui import QColor, QIcon, QPixmap
from PySide6.QtWidgets import (
    QCheckBox,
    QColorDialog,
    QComboBox,
    QDoubleSpinBox,
    QFormLayout,
    QPushButton,
    QTreeWidget,
    QTreeWidgetItem,
    QVBoxLayout,
    QWidget,
)

from ...constants import CONSTANT
from ..i18n import tr
from ..theme import theme_manager


class SceneLayers(QWidget):
    """Keep per-object visibility and appearance while changing iteration or component."""

    changed = Signal()

    def __init__(self, parent=None) -> None:
        super().__init__(parent)
        self._styles: dict[str, dict] = {}
        self._defaults: dict[str, dict] = {}
        self._keys: tuple[str, ...] = ()
        self._presets: dict[str, tuple[str, dict[str, dict]]] = {}
        self._preset_choices: dict[str, str] = {}
        self._preset_group: str | None = None
        layout = QVBoxLayout(self)
        layout.setContentsMargins(*theme_manager.palette.layout.zero_margins)
        self.preset = QComboBox()
        self.preset.setAccessibleName(tr("ui.scene_layers.preset"))
        self.preset.currentIndexChanged.connect(self._preset_selected)
        self.preset.hide()
        layout.addWidget(self.preset)
        self.tree = QTreeWidget()
        self.tree.setHeaderHidden(True)
        self.tree.itemChanged.connect(self._visibility_changed)
        self.tree.currentItemChanged.connect(self._selection_changed)
        layout.addWidget(self.tree, 1)
        self.appearance = QWidget()
        form = self.form = QFormLayout(self.appearance)
        self.color = QPushButton()
        self.color.clicked.connect(self._choose_color)
        self.opacity = self._number(0, 1, 0.05)
        self.line_width = self._number(0.1, 10, 0.1)
        self.point_size = self._number(1, 20, 0.5)
        self.lighting = QCheckBox()
        self.scalars = QCheckBox()
        self.edges = QCheckBox()
        self.density_threshold = self._number(0, 1, 0.05)
        self.density_threshold.setDecimals(3)
        self.colormap = QComboBox()
        for name in theme_manager.palette.viewer.render.material_colormaps:
            self.colormap.addItem(name, name)
        self.scalar_bar = QCheckBox()
        self._labels = []
        for key, widget in (
            ("color", self.color),
            ("opacity", self.opacity),
            ("line_width", self.line_width),
            ("point_size", self.point_size),
            ("lighting", self.lighting),
            ("scalars", self.scalars),
            ("edges", self.edges),
            ("density_threshold", self.density_threshold),
            ("colormap", self.colormap),
            ("scalar_bar", self.scalar_bar),
        ):
            form.addRow(tr("ui.scene_layers." + key), widget)
            self._labels.append((form.labelForField(widget), key))
        for key, widget in (
            ("opacity", self.opacity),
            ("line_width", self.line_width),
            ("point_size", self.point_size),
            ("density_threshold", self.density_threshold),
        ):
            widget.valueChanged.connect(lambda value, key=key: self._set(key, value))
        self.lighting.toggled.connect(lambda value: self._set("lighting", value))
        self.scalars.toggled.connect(lambda value: self._set("scalars", value))
        self.edges.toggled.connect(lambda value: self._set("edges", value))
        self.colormap.currentIndexChanged.connect(
            lambda: self._set("colormap", self.colormap.currentData())
        )
        self.scalar_bar.toggled.connect(lambda value: self._set("scalar_bar", value))
        layout.addWidget(self.appearance)
        self.appearance.setEnabled(False)

    @staticmethod
    def _number(minimum: float, maximum: float, step: float) -> QDoubleSpinBox:
        widget = QDoubleSpinBox()
        widget.setRange(minimum, maximum)
        widget.setSingleStep(step)
        widget.setKeyboardTracking(False)
        return widget

    def set_layers(
        self, entries: list[tuple[str, str, dict]], *, selected_key: str | None = None
    ) -> None:
        """Bind layer descriptions while preserving appearance by stable identifier.

        Args:
            entries: Identifier, display label and default rendering properties for each layer.
                Geometry keys and result paths refresh with each iteration.
            selected_key: Layer to select; None retains the current selection when available.
        """
        selected = self.tree.currentItem()
        if selected_key is None and selected is not None:
            selected_key = selected.data(0, Qt.ItemDataRole.UserRole)
        self._keys = tuple(key for key, _, _ in entries)
        self._defaults = {key: defaults.copy() for key, _, defaults in entries}
        self.tree.blockSignals(True)
        try:
            self.tree.clear()
            for key, label, defaults in entries:
                previous = self._styles.get(key, {})
                style = defaults.copy()
                for option in (
                    "visible",
                    "color",
                    "opacity",
                    "line_width",
                    "point_size",
                    "lighting",
                    "scalars",
                    "edges",
                    "density_threshold",
                    "colormap",
                    "scalar_bar",
                ):
                    if option in previous:
                        style[option] = previous[option]
                self._styles[key] = style
                item = QTreeWidgetItem([label])
                item.setData(0, Qt.ItemDataRole.UserRole, key)
                item.setCheckState(
                    0,
                    Qt.CheckState.Checked
                    if style["visible"]
                    else Qt.CheckState.Unchecked,
                )
                self.tree.addTopLevelItem(item)
                if key == selected_key:
                    self.tree.setCurrentItem(item)
            if self.tree.currentItem() is None and entries:
                self.tree.setCurrentItem(self.tree.topLevelItem(0))
        finally:
            self.tree.blockSignals(False)
        row_height = (
            self.tree.sizeHintForRow(0) if entries else self.tree.fontMetrics().height()
        )
        self.tree.setMaximumHeight(
            min(
                theme_manager.palette.layout.observer.layer_list_maximum_height,
                row_height * max(3, len(entries)) + 2 * self.tree.frameWidth(),
            )
        )
        self._selection_changed()

    @property
    def styles(self) -> dict[str, dict]:
        """Return independent render descriptions for the currently listed layers."""
        return {key: deepcopy(self._styles[key]) for key in self._keys}

    def set_presets(
        self, group: str, presets: dict[str, tuple[str, dict[str, dict]]]
    ) -> None:
        """Offer layer presets followed by an editable custom mode.

        Args:
            group: Stable component identifier used to retain its selected preset.
            presets: Preset keys mapped to display labels and visible layers. Each visible
                layer can override its default appearance for this view.
                Empty presets hide the selector, as for finite-element result layers.
        """
        self._presets = presets
        self._preset_group = group if presets else None
        self.preset.blockSignals(True)
        try:
            self.preset.clear()
            for key, (label, _layers) in presets.items():
                self.preset.addItem(label, key)
            if presets:
                self.preset.addItem(tr("ui.scene_layers.custom"), "custom")
                selected = self._preset_choices.get(group, next(iter(presets)))
                self.preset.setCurrentIndex(max(0, self.preset.findData(selected)))
                self._preset_choices[group] = self.preset.currentData()
        finally:
            self.preset.blockSignals(False)
        self.preset.setVisible(bool(presets))
        self._apply_preset()

    def _apply_preset(self) -> None:
        key = self.preset.currentData()
        if key not in self._presets:
            return
        _label, visible_layers = self._presets[key]
        self.tree.blockSignals(True)
        try:
            for index, name in enumerate(self._keys):
                self._styles[name] = (
                    self._defaults[name]
                    | visible_layers.get(name, {})
                    | {
                        "visible": name in visible_layers,
                    }
                )
                self.tree.topLevelItem(index).setCheckState(
                    0,
                    Qt.CheckState.Checked
                    if self._styles[name]["visible"]
                    else Qt.CheckState.Unchecked,
                )
            visible = [
                index
                for index, name in enumerate(self._keys)
                if self._styles[name]["visible"]
            ]
            if visible:
                selected = next(
                    (
                        index
                        for index in visible
                        if self._styles[self._keys[index]]["representation"]
                        == "control-net"
                    ),
                    visible[0],
                )
                self.tree.setCurrentItem(self.tree.topLevelItem(selected))
        finally:
            self.tree.blockSignals(False)
        self._selection_changed()

    def _preset_selected(self, _index: int) -> None:
        key = self.preset.currentData()
        self._preset_choices[self._preset_group] = key
        if key != "custom":
            self._apply_preset()
            self.changed.emit()

    def _mark_custom(self) -> None:
        if self._preset_group is not None:
            self._preset_choices[self._preset_group] = "custom"
            self.preset.blockSignals(True)
            self.preset.setCurrentIndex(self.preset.findData("custom"))
            self.preset.blockSignals(False)

    def reset(self) -> None:
        self._styles.clear()
        self._preset_choices.clear()
        self.set_layers([])
        self.set_presets("", {})

    def apply_language(self) -> None:
        self.preset.setAccessibleName(tr("ui.scene_layers.preset"))
        index = self.preset.findData("custom")
        if index >= 0:
            self.preset.setItemText(index, tr("ui.scene_layers.custom"))
        for label, key in self._labels:
            label.setText(tr("ui.scene_layers." + key))
        self.density_threshold.setToolTip(tr("ui.scene_layers.density_threshold_hint"))
        self._selection_changed()

    def _selection_changed(self, *_args) -> None:
        item = self.tree.currentItem()
        self.appearance.setEnabled(item is not None)
        if item is None:
            return
        style = self._styles[item.data(0, Qt.ItemDataRole.UserRole)]
        self._show_color(style["color"])
        representation = style["representation"]
        density = "density_threshold" in style
        self.form.labelForField(self.scalars).setText(
            tr(
                "ui.scene_layers.density_scalars"
                if density
                else "ui.scene_layers.scalars"
            )
        )
        self.density_threshold.setToolTip(tr("ui.scene_layers.density_threshold_hint"))
        self.form.setRowVisible(self.density_threshold, density)
        self.form.setRowVisible(self.colormap, density and style["scalars"])
        self.form.setRowVisible(self.scalar_bar, density and style["scalars"])
        self.form.setRowVisible(self.color, not style["scalars"])
        self.form.setRowVisible(
            self.line_width, representation != "surface" or style["edges"]
        )
        self.form.setRowVisible(self.point_size, representation == "control-net")
        self.form.setRowVisible(self.lighting, representation == "surface")
        self.form.setRowVisible(self.scalars, "case" in style or density)
        self.form.setRowVisible(
            self.edges, representation == "surface" and ("case" in style or density)
        )
        for key, widget in (
            ("opacity", self.opacity),
            ("line_width", self.line_width),
            ("point_size", self.point_size),
            ("lighting", self.lighting),
            ("scalars", self.scalars),
            ("edges", self.edges),
            ("density_threshold", self.density_threshold),
            ("colormap", self.colormap),
            ("scalar_bar", self.scalar_bar),
        ):
            if key not in style:
                continue
            widget.blockSignals(True)
            if key == "colormap":
                widget.setCurrentIndex(widget.findData(style[key]))
            elif key in ("lighting", "scalars", "edges", "scalar_bar"):
                widget.setChecked(style[key])
            else:
                widget.setValue(style[key])
            widget.blockSignals(False)

    def _visibility_changed(self, item: QTreeWidgetItem, _column: int) -> None:
        style = self._styles[item.data(0, Qt.ItemDataRole.UserRole)]
        visible = item.checkState(0) == Qt.CheckState.Checked
        if style["visible"] == visible:
            return
        style["visible"] = visible
        self._mark_custom()
        self.changed.emit()

    def _set(self, key: str, value) -> None:
        item = self.tree.currentItem()
        if item is not None:
            style = self._styles[item.data(0, Qt.ItemDataRole.UserRole)]
            if style[key] == value:
                return
            style[key] = value
            self._mark_custom()
            if key in ("scalars", "edges"):
                self._selection_changed()
            self.changed.emit()

    def _choose_color(self) -> None:
        item = self.tree.currentItem()
        if item is None:
            return
        color = QColorDialog.getColor(QColor(self.color.text()), self)
        if color.isValid():
            self._show_color(color.name())
            self._set("color", color.name())

    def _show_color(self, value: str) -> None:
        self.color.setText(value)
        swatch = QPixmap(self.color.iconSize())
        swatch.fill(QColor(value))
        self.color.setIcon(QIcon(swatch))


def layer_style(
    mesh_key: str,
    representation: str,
    color: str,
    *,
    visible: bool = True,
    opacity: float = 1.0,
    density: bool = False,
) -> dict:
    """Describe a layer without depending on Qt or VTK actor instances."""
    geometry = theme_manager.palette.viewer.geometry
    style = dict(
        mesh_key=mesh_key,
        representation=representation,
        color=color,
        visible=visible,
        opacity=opacity,
        line_width=geometry.result_line_width,
        point_size=geometry.control_point_size,
        lighting=True,
        scalars=False,
        edges=False,
    )
    if density:
        style.update(
            density_threshold=CONSTANT.KERNEL.VISUALIZATION.SIMP_DENSITY_THRESHOLD_RATIO,
            colormap=theme_manager.palette.viewer.render.result_colormap,
            scalar_bar=True,
            scalars=True,
        )
    return style
