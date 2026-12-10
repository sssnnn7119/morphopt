"""Finite-element workspace: private iteration model, independent worker, result export."""

from __future__ import annotations

import codecs
from pathlib import Path

import numpy as np
import torchfea
from PySide6.QtCore import QProcess, Qt, Signal
from PySide6.QtWidgets import (
    QAbstractItemView,
    QCheckBox,
    QComboBox,
    QFormLayout,
    QGroupBox,
    QHBoxLayout,
    QHeaderView,
    QInputDialog,
    QLabel,
    QMessageBox,
    QPlainTextEdit,
    QPushButton,
    QScrollArea,
    QSplitter,
    QTableWidget,
    QTableWidgetItem,
    QTabWidget,
    QTreeWidgetItem,
    QVBoxLayout,
    QWidget,
)

from ...postprocess import (
    CONTOUR_FIELDS,
    RESULT_FIELDS,
    TABLE_WRITERS,
    FiniteElementResults,
    IterationModel,
    ResultLocation,
    cpu_torch_defaults,
    normalize_export_name,
)
from ...postprocess.archive import load_solved_model
from ...postprocess.visualization import add_result_layers, finite_element_scene
from ..application.fields import load_value_fields
from ..application.finite_element import (
    FiniteElementResult,
    FiniteElementSession,
)
from ..i18n import tr
from ..model.fields import FieldSpec
from ..presentation.result_fields import (
    contour_label_key,
    export_format_label,
    field_label,
)
from ..processes import start_worker
from ..theme import theme_manager
from ..visualization.rendering import add_orientation_axes
from .file_dialogs import choose_directory, choose_save_file
from .scene_layers import SceneLayers, layer_style
from .sequence_input import SequenceInput
from .viewport import PlotViewport


class FiniteElementPage(QWidget):
    """Inspect finite-element results, edit analysis loads, run analyses, and export selected
    fields.
    """

    selectionChanged = Signal(str, int)
    busyChanged = Signal(bool)

    def __init__(self, parent=None):
        """Initialize FiniteElementPage and its configuration state.

        Args:
            parent: Parent Qt widget; None creates a top-level widget.
        """
        super().__init__(parent)
        self.session = FiniteElementSession()
        self._job = ""
        self._status_key = ""
        self._status_values = {}
        self._cancelled = False
        self._render_pending = False
        self._loading = False
        self._folder = ""
        self.cases: tuple[FiniteElementResult, ...] = ()
        self._result_fields = None
        self._process = QProcess(self)
        self._output_decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")
        self._process.readyReadStandardOutput.connect(self._read_output)
        self._process.finished.connect(self._finished)
        self._process.errorOccurred.connect(self._process_error)

        layout = QVBoxLayout(self)
        layout.setContentsMargins(*theme_manager.palette.layout.zero_margins)
        self._texts = []
        self.selection_controls = QWidget()
        row = QFormLayout(self.selection_controls)
        self.iteration_title = self._label("ui.fea.iteration")
        self.iterations = QComboBox()
        self.iterations.setSizeAdjustPolicy(QComboBox.SizeAdjustPolicy.AdjustToContents)
        self.iterations.setMinimumContentsLength(5)
        self.iterations.setMinimumWidth(
            theme_manager.palette.layout.finite_element.iteration_selector_minimum_width
        )
        self.iterations.currentIndexChanged.connect(self._iteration_changed)
        row.addRow(self.iteration_title, self.iterations)
        self.status = QLabel()
        self.status.setProperty("textRole", "muted")
        self.status.setWordWrap(True)
        row.addRow(self.status)

        split = QSplitter(Qt.Orientation.Horizontal)
        controls = QWidget()
        self.controls = controls
        self._layer_data = {}
        col = QVBoxLayout(controls)
        col.setContentsMargins(*theme_manager.palette.layout.zero_margins)
        col.addWidget(self.selection_controls)
        self.layers = SceneLayers()
        self.layers.changed.connect(self._render)
        self.layers.tree.currentItemChanged.connect(self._layer_selected)
        col.addWidget(self.layers, 2)
        self.loads_group = QGroupBox()
        self._texts.append((self.loads_group, "ui.fea.loads"))
        loads_layout = QVBoxLayout(self.loads_group)
        hint = self._label("ui.fea.loads_hint")
        hint.setWordWrap(True)
        hint.setProperty("textRole", "muted")
        loads_layout.addWidget(hint)
        self.loads = QTableWidget(0, 4)
        self.loads.setMinimumHeight(
            theme_manager.palette.layout.finite_element.load_table_minimum_height
        )
        self.loads.horizontalHeader().setSectionResizeMode(
            QHeaderView.ResizeMode.ResizeToContents
        )
        self.loads.horizontalHeader().setSectionResizeMode(
            3, QHeaderView.ResizeMode.ResizeToContents
        )
        self.loads.setSelectionBehavior(QAbstractItemView.SelectionBehavior.SelectRows)
        self.loads.itemChanged.connect(self._load_edited)
        loads_layout.addWidget(self.loads)
        row = QHBoxLayout()
        self.solve = self._button("ui.fea.solve", self.start_analysis)
        self.solve.setProperty("actionRole", "primary")
        self.stop = self._button("ui.fea.stop", self._stop)
        self.stop.setProperty("actionRole", "danger")
        for button in (self.solve, self.stop):
            row.addWidget(button)
        loads_layout.insertLayout(1, row)
        col.addWidget(self.loads_group, 2)

        self.exports_group = QGroupBox()
        self._texts.append((self.exports_group, "ui.fea.export"))
        export_layout = QVBoxLayout(self.exports_group)
        row = QHBoxLayout()
        row.addWidget(self._label("ui.fea.export_location"))
        self.export_location = QComboBox()
        for location in ResultLocation:
            self.export_location.addItem(
                tr("ui.fea.location_" + location.value), location.value
            )
        self.export_location.currentIndexChanged.connect(self._update_export_fields)
        row.addWidget(self.export_location, 1)
        export_layout.addLayout(row)
        self.field_checks = {}
        for key in RESULT_FIELDS:
            check = QCheckBox()
            check.setChecked(True)
            self.field_checks[key] = check
            export_layout.addWidget(check)
        self.no_gauss = self._label("ui.fea.no_gauss")
        self.no_gauss.setWordWrap(True)
        self.no_gauss.setProperty("textRole", "muted")
        export_layout.addWidget(self.no_gauss)
        self.no_reference_points = self._label("ui.fea.no_reference_points")
        self.no_reference_points.setWordWrap(True)
        self.no_reference_points.setProperty("textRole", "muted")
        export_layout.addWidget(self.no_reference_points)
        self.export_button = self._button("ui.fea.export_data", self.export_fields)
        export_layout.addWidget(self.export_button)
        hint = self._label("ui.fea.export_hint")
        hint.setWordWrap(True)
        hint.setProperty("textRole", "muted")
        export_layout.addWidget(hint)
        self.native_export_button = self._button(
            "ui.fea.export_native", self.export_native_results
        )
        export_layout.addWidget(self.native_export_button)
        col.addWidget(self.exports_group)

        self.output = QPlainTextEdit()
        self.output.setReadOnly(True)
        self.output.setMaximumBlockCount(
            theme_manager.palette.layout.finite_element.output_maximum_blocks
        )
        self.analysis_tabs = QTabWidget()
        col.removeWidget(self.loads_group)
        col.removeWidget(self.exports_group)
        self.analysis_tabs.addTab(self.loads_group, tr("ui.fea.loads"))
        self.analysis_tabs.addTab(self.exports_group, tr("ui.fea.export"))
        self.analysis_tabs.addTab(self.output, tr("ui.scene_layers.solve_log"))
        col.addWidget(self.analysis_tabs, 2)
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setWidget(controls)
        self.controls_scroll = scroll
        split.addWidget(scroll)

        view = QWidget()
        self.view = view
        view_layout = QVBoxLayout(view)
        view_layout.setContentsMargins(*theme_manager.palette.layout.zero_margins)
        row = QFormLayout()
        self.display_field = QComboBox()
        self.display_field.currentIndexChanged.connect(self._render)
        row.addRow(self._label("ui.fea.display"), self.display_field)
        self.contour_hint = self._label("ui.fea.contour_averaged")
        self.contour_hint.setProperty("textRole", "muted")
        row.addRow(self.contour_hint)
        self.deformed = QCheckBox()
        self._texts.append((self.deformed, "ui.fea.deformed"))
        self.deformed.setChecked(True)
        self.deformed.toggled.connect(self._render)
        row.addRow(self.deformed)
        col.insertLayout(2, row)
        self.viewport = PlotViewport(self)
        view_layout.addWidget(self.viewport, 1)
        split.addWidget(view)
        split.setSizes(list(theme_manager.palette.layout.finite_element.split_sizes))
        layout.addWidget(split, 1)
        self.apply_language()
        self._update_buttons()

    def _button(self, key, slot):
        button = QPushButton()
        self._texts.append((button, key))
        button.clicked.connect(slot)
        return button

    def _label(self, key):
        label = QLabel()
        self._texts.append((label, key))
        return label

    def is_running(self) -> bool:
        """Return is running.

        Returns:
            bool: Is running.
        """
        return self._process.state() != QProcess.ProcessState.NotRunning

    def synchronize_result(self, folder: str, iteration: int) -> None:
        """Follow the analysis selection without discarding edits to the same model.

        Args:
            folder (str): Directory containing the optimization run or archive.
            iteration (int): Iteration index associated with the saved or current model state.
        """
        if self.is_running():
            return
        source = self.session.source
        if (
            source is not None
            and Path(source.folder) == Path(folder)
            and source.iteration == iteration
        ):
            self._set_folder(folder, iteration)
        else:
            self.import_iteration(folder, iteration)

    def _set_folder(self, folder: str, iteration: int | None = None) -> None:
        normalized = str(Path(folder).resolve())
        if normalized != self._folder:
            self.layers.reset()
        if normalized != self._folder or iteration != self.iterations.currentData():
            self._layer_data.clear()
        self._folder = normalized
        self.iterations.blockSignals(True)
        self.iterations.clear()
        for value in IterationModel.iterations(folder):
            self.iterations.addItem(str(value), value)
        index = (
            self.iterations.findData(iteration)
            if iteration is not None
            else self.iterations.count() - 1
        )
        self.iterations.setCurrentIndex(index)
        self.iterations.blockSignals(False)
        self._update_cases()
        self._update_buttons()

    def _iteration_changed(self, *_args) -> None:
        self._layer_data.clear()
        self._update_cases()
        self._load_selected()
        if self._has_selected_model():
            self.selectionChanged.emit(self._folder, self.iterations.currentData())

    @property
    def current_result(self) -> FiniteElementResult | None:
        """Return the result selected in the shared layer list."""
        item = self.layers.tree.currentItem()
        key = item.data(0, Qt.ItemDataRole.UserRole) if item is not None else None
        return next((entry for entry in self.cases if entry.key == key), None)

    def _update_cases(self, selected: FiniteElementResult | None = None) -> None:
        selected = selected or self.current_result
        iteration = self.iterations.currentData()
        self.cases = (
            self.session.result_options(self._folder, iteration)
            if iteration is not None
            else ()
        )
        self._sync_layers(selected)

    def import_iteration(self, folder: str, iteration: int) -> None:
        """Return import iteration.

        Args:
            folder (str): Directory containing the optimization run or archive.
            iteration (int): Iteration index associated with the saved or current model state.
        """
        if self.is_running():
            QMessageBox.information(
                self, tr("ui.workspace.finite_element"), tr("ui.fea.busy")
            )
            return
        self._set_folder(folder, iteration)
        if self.iterations.currentIndex() < 0:
            QMessageBox.warning(
                self,
                tr("ui.workspace.finite_element"),
                tr("ui.fea.missing_iteration_model", iteration=iteration),
            )
            return
        self._load_selected()

    def _load_selected(self, *_args) -> None:
        if self.is_running() or self.iterations.currentData() is None:
            return
        entry = self.current_result
        if entry is None:
            return
        # Discard the unsolved load-edit preview before restoring a saved solution.
        if self.session.result is None:
            self._layer_data.clear()
        try:
            self.session.select_result(entry)
        except Exception as exc:
            if self.session.source is not None:
                source = self.session.source
                self._set_folder(source.folder, source.iteration)
            self._sync_layers(self.session.selected_result)
            QMessageBox.warning(self, tr("ui.fea.import_failed"), str(exc))
            self._update_buttons()
            return
        self.output.setPlainText(
            entry.log_path.read_text(encoding="utf-8") if entry.log_path else ""
        )
        self._populate_loads()
        if entry.is_original:
            self._set_status("imported", iteration=entry.source.iteration)
        else:
            self._set_status(
                "viewing_analysis",
                number=entry.number,
                iteration=entry.source.iteration,
            )
        self._sync_layers()
        self._render()
        self._update_buttons()

    def _populate_loads(self) -> None:
        self._loading = True
        try:
            values = self.session.load_values()
            self.loads.setRowCount(len(values))
            for row, (name, kind, target, _enabled, numbers) in enumerate(values):
                for column, text in enumerate((name, kind, target)):
                    item = QTableWidgetItem(text)
                    item.setFlags(item.flags() & ~Qt.ItemFlag.ItemIsEditable)
                    self.loads.setItem(row, column, item)
                fields = load_value_fields(kind)
                editor = SequenceInput(
                    FieldSpec(
                        "values",
                        "ui.fea.load_parameters",
                        f"vec{numbers.size}",
                        tuple(numbers.reshape(-1).tolist()),
                        components=tuple(field.label_key for field in fields),
                    ),
                    numbers.reshape(-1).tolist(),
                )
                editor.changed.connect(self._load_edited)
                self.loads.setCellWidget(row, 3, editor)
            self.loads.resizeRowsToContents()
        finally:
            self._loading = False

    def _load_edited(self, *_args) -> None:
        if self._loading:
            return
        self.session.result = None
        self._layer_data.clear()
        self._set_status("loads_modified")
        self._update_buttons()
        self._render()

    def start_analysis(self) -> None:
        """Start analysis."""
        if self.is_running() or not self._has_selected_model():
            return
        try:
            values = {}
            enabled = {
                name: state
                for name, _kind, _target, state, _numbers in self.session.load_values()
            }
            for row in range(self.loads.rowCount()):
                name = self.loads.item(row, 0).text()
                numbers = self.loads.cellWidget(row, 3).value()
                values[name] = (
                    enabled[name],
                    np.asarray(numbers, dtype=float).reshape(-1).tolist(),
                )
            self.session.apply_loads(values)
            request = self.session.solve_request()
        except Exception as exc:
            QMessageBox.warning(self, tr("ui.fea.invalid_loads"), str(exc))
            return
        self._start_worker("solve", request)

    def _start_worker(self, job: str, request: Path) -> None:
        self._job, self._cancelled = job, False
        self.output.clear()
        self._output_decoder.reset()
        self._set_status("solving" if job == "solve" else "exporting")
        start_worker(self._process, request)
        self._update_buttons()

    def _read_output(self, *, final: bool = False) -> None:
        text = self._output_decoder.decode(
            bytes(self._process.readAllStandardOutput()),
            final=final,
        )
        cursor = self.output.textCursor()
        cursor.movePosition(cursor.MoveOperation.End)
        cursor.insertText(text)
        self.output.setTextCursor(cursor)

    def _finished(self, code: int, *_args) -> None:
        self._read_output(final=True)
        try:
            if self._cancelled:
                self._set_status("stopped")
            elif code:
                self._set_status("failed")
            elif self._job == "solve":
                entry = self.session.accept_solution(self.output.toPlainText())
                self._update_cases(selected=entry)
                self._populate_loads()
                self._layer_data.clear()
                self._set_status("solved")
                self._render()
            elif self._job == "export_native":
                self._set_status("native_exported")
            else:
                self._set_status("exported")
        except Exception as exc:
            self._set_status("failed")
            self.output.appendPlainText(str(exc))
        self._update_buttons()

    def _process_error(self, error) -> None:
        if error == QProcess.ProcessError.FailedToStart:
            self._set_status("failed")
            self.output.appendPlainText(self._process.errorString())
            self._update_buttons()

    def _stop(self) -> None:
        self._cancelled = True
        self._process.kill()

    def _update_buttons(self) -> None:
        busy = self.is_running()
        has_model = self._has_selected_model()
        for widget in (self.iterations, self.layers.tree):
            widget.setEnabled(not busy)
        self.loads.setEnabled(not busy and has_model)
        self.solve.setEnabled(not busy and has_model)
        self.stop.setEnabled(busy)
        self.export_button.setEnabled(
            not busy and has_model and self.session.result is not None
        )
        self.export_location.setEnabled(not busy)
        self.native_export_button.setEnabled(not busy and has_model)
        self._update_display_fields()
        self._update_export_fields()
        self.busyChanged.emit(busy)

    def _update_display_fields(self) -> None:
        controller, result = self.session.controller, self.session.result
        if controller is None or result is None:
            self._result_fields = None
        elif (
            self._result_fields is None
            or self._result_fields.controller is not controller
            or self._result_fields.result is not result
        ):
            self._result_fields = FiniteElementResults(controller, result)
        fields = (
            self._result_fields.contour_fields
            if self._result_fields is not None
            else CONTOUR_FIELDS
        )
        selected = self.display_field.currentData()
        items = tuple(
            (tr(contour_label_key(field), component=field.key), field.key)
            for field in fields
        )
        current = tuple(
            (self.display_field.itemText(index), self.display_field.itemData(index))
            for index in range(self.display_field.count())
        )
        if current != items:
            self.display_field.blockSignals(True)
            try:
                self.display_field.clear()
                for field, (label, key) in zip(fields, items, strict=True):
                    self.display_field.addItem(label, key)
                    hint = (
                        "ui.fea.contour_nodal_hint"
                        if field.source == "displacement"
                        else "ui.fea.contour_average_hint"
                    )
                    self.display_field.setItemData(
                        self.display_field.count() - 1,
                        tr(hint),
                        Qt.ItemDataRole.ToolTipRole,
                    )
                index = self.display_field.findData(selected)
                self.display_field.setCurrentIndex(max(index, 0))
            finally:
                self.display_field.blockSignals(False)
        self.display_field.setEnabled(self._result_fields is not None)
        field = next(
            item for item in fields if item.key == self.display_field.currentData()
        )
        projected = self._result_fields is not None and field.source != "displacement"
        hint = tr(
            "ui.fea.contour_average_hint" if projected else "ui.fea.contour_nodal_hint"
        )
        self.display_field.setToolTip(hint)
        self.contour_hint.setToolTip(hint)
        self.contour_hint.setVisible(projected)

    def _update_export_fields(self, *_args) -> None:
        location = ResultLocation(self.export_location.currentData())
        available = set(RESULT_FIELDS)
        has_result = (
            self.session.controller is not None and self.session.result is not None
        )
        if has_result:
            try:
                available = set(self._result_fields.available_fields(location))
            except Exception as exc:
                available = set()
                self.output.appendPlainText(str(exc))
        for key, check in self.field_checks.items():
            provider = RESULT_FIELDS[key]
            check.setVisible(provider.location is location and key in available)
            check.setEnabled(not self.is_running() and key in available)
        self.no_gauss.setVisible(
            location is ResultLocation.ELEMENTS
            and has_result
            and not any(
                key in available and field.gauss_kind
                for key, field in RESULT_FIELDS.items()
            )
        )
        self.no_reference_points.setVisible(
            location is ResultLocation.REFERENCE_POINTS and has_result and not available
        )
        self.export_button.setEnabled(
            not self.is_running()
            and self._has_selected_model()
            and has_result
            and any(
                key in available and provider.location is location
                for key, provider in RESULT_FIELDS.items()
            )
        )

    def _has_selected_model(self) -> bool:
        return (
            self.session.controller is not None
            and self.current_result == self.session.selected_result
        )

    def export_fields(self) -> None:
        """Export fields."""
        if self.is_running():
            return
        if not self._has_selected_model() or self.session.result is None:
            QMessageBox.information(
                self, tr("ui.fea.export"), tr("ui.fea.result_required")
            )
            return
        location = ResultLocation(self.export_location.currentData())
        fields = [
            key
            for key, check in self.field_checks.items()
            if RESULT_FIELDS[key].location is location
            and check.isEnabled()
            and check.isChecked()
        ]
        if not fields:
            QMessageBox.information(
                self, tr("ui.fea.export"), tr("ui.fea.choose_fields")
            )
            return
        name = f"fea_iter_{self.session.source.iteration}_{self.session.selected_result.key}_{location.value}"
        selection = choose_save_file(
            self,
            tr("ui.fea.export"),
            self._folder,
            name,
            {key: export_format_label(key) for key in TABLE_WRITERS},
        )
        if selection is None:
            return
        try:
            request = self.session.export_request(
                str(selection.path),
                selection.format,
                fields,
                location=location.value,
                overwrite=selection.overwrite,
            )
        except Exception as exc:
            QMessageBox.warning(self, tr("ui.fea.export"), str(exc))
            return
        self._start_worker("export", request)

    def export_native_results(self) -> None:
        """Export native results."""
        if self.is_running() or not self._has_selected_model():
            return
        name, accepted = QInputDialog.getText(
            self,
            tr("ui.fea.export_native"),
            tr("ui.fea.export_native_name"),
            text=f"iteration_{self.session.source.iteration}",
        )
        if not accepted:
            return
        try:
            name = normalize_export_name(name)
        except ValueError:
            QMessageBox.warning(
                self, tr("ui.fea.export_native"), tr("ui.fea.invalid_export_name")
            )
            return
        directory = choose_directory(self, tr("ui.fea.export_native"), self._folder)
        if not directory:
            return
        try:
            request = self.session.native_export_request(directory, name)
        except Exception as exc:
            QMessageBox.warning(self, tr("ui.fea.export_native"), str(exc))
            return
        self._start_worker("export_native", request)

    def _sync_layers(self, selected: FiniteElementResult | None = None) -> None:
        selected = selected or self.current_result
        selected_key = selected.key if selected is not None else None
        if not any(entry.key == selected_key for entry in self.cases):
            selected_key = self.cases[0].key if self.cases else None
        entries = []
        colors = theme_manager.palette.viewer.geometry.instance_colors
        for index, entry in enumerate(self.cases):
            if entry.is_original:
                label = (
                    tr("ui.fea.original_case", case=entry.source.case)
                    if entry.source.case is not None
                    else tr("ui.fea.model_loads")
                )
            else:
                label = tr(
                    "ui.fea.analysis_result",
                    number=entry.number,
                    time=entry.created_at.strftime("%H:%M:%S"),
                )
            style = layer_style(
                entry.key,
                "surface",
                colors[index % len(colors)],
                visible=entry.key == selected_key,
            )
            style.update(
                scalars=True,
                case=entry.source.case,
                analysis=not entry.is_original,
                iteration=entry.source.iteration,
                model_path=str(entry.model_path),
                result_path=str(entry.result_path) if entry.result_path else None,
            )
            entries.append((entry.key, label, style))
        self.layers.set_layers(entries, selected_key=selected_key)
        self.layers.tree.blockSignals(True)
        try:
            for index, entry in enumerate(self.cases):
                item = self.layers.tree.topLevelItem(index)
                item.setToolTip(
                    0,
                    tr(
                        "ui.fea.result_hint",
                        iteration=entry.source.iteration,
                        case=entry.source.case
                        if entry.source.case is not None
                        else "—",
                    ),
                )
        finally:
            self.layers.tree.blockSignals(False)

    def _layer_selected(self, item: QTreeWidgetItem | None) -> None:
        """Load the layer selected for editing without changing visibility checkboxes."""
        if item is not None and self.current_result != self.session.selected_result:
            self._load_selected()

    def _case_geometry(
        self, entry: FiniteElementResult, field: str | None
    ) -> tuple[dict, dict]:
        """Cache meshes and contours without reinitializing a model for each overlay.

        Cases saved from the same model share its initialized assembly. Restore
        the selected case after extracting another case so load editing and
        result export keep using the user's selection.
        """
        key = (entry, field, self.deformed.isChecked())
        if key in self._layer_data:
            return self._layer_data[key]
        if entry == self.session.selected_result:
            controller, result = self.session.controller, self.session.result
        elif entry.result_path is not None:
            selected = self.session.selected_result
            if selected is not None and selected.model_path == entry.model_path:
                controller = self.session.controller
                result = torchfea.solver.StaticResult.load(str(entry.result_path))
            else:
                controller, result = load_solved_model(
                    entry.model_path, entry.result_path
                )
        else:
            return {}, {}
        original = controller.assembly.get_work_conditions()
        try:
            if result is not None:
                controller.assembly.set_work_conditions(result.work_conditions)
            meshes, values = finite_element_scene(
                controller, result, field, deformed=self.deformed.isChecked()
            )
        finally:
            controller.assembly.set_work_conditions(original)
        self._layer_data[key] = meshes, values
        return meshes, values

    def _render(self, *_args) -> None:
        self._render_pending = True
        self._update_display_fields()
        if not self.view.isVisible() or self.session.controller is None:
            return
        try:
            with cpu_torch_defaults():
                field = self.display_field.currentData()
                layers = self.layers.styles
                scene = []
                for entry in self.cases:
                    layer = layers.get(entry.key)
                    if layer and layer["visible"]:
                        meshes, values = self._case_geometry(
                            entry, field if layer["scalars"] else None
                        )
                        scene.append(
                            (
                                entry.key,
                                meshes,
                                values if layer["scalars"] else {},
                                layer,
                            )
                        )
                render_style = theme_manager.palette.viewer.render

                def build(plotter):
                    add_result_layers(
                        plotter,
                        scene,
                        field,
                        colormap=render_style.result_colormap,
                        text_color=theme_manager.palette.text,
                        nan_color=theme_manager.palette.neutral,
                        minimum_span=render_style.minimum_scalar_span,
                    )
                    add_orientation_axes(plotter)

                self.viewport.rebuild(build)
            self._render_pending = False
        except Exception as exc:
            self.output.appendPlainText(tr("ui.fea.preview_failed", error=exc))

    def showEvent(self, event):
        """Refresh deferred content when the widget becomes visible.

        Args:
            event: Qt event delivered to this widget or event filter.
        """
        super().showEvent(event)
        if self._render_pending:
            self._render()

    def _set_status(self, key: str, **values) -> None:
        self._status_key, self._status_values = key, values
        self.status.setText(tr("ui.fea." + key, **values))

    def apply_language(self) -> None:
        """Update visible labels using the active application locale."""
        self.layers.apply_language()
        for index, key in enumerate(
            ("ui.fea.loads", "ui.fea.export", "ui.scene_layers.solve_log")
        ):
            self.analysis_tabs.setTabText(index, tr(key))
        for widget, key in self._texts:
            if isinstance(widget, QGroupBox):
                widget.setTitle(tr(key))
            else:
                widget.setText(tr(key))
        for key, check in self.field_checks.items():
            check.setText(field_label(key, RESULT_FIELDS[key].description))
        self.native_export_button.setToolTip(tr("ui.fea.export_native_hint"))
        self.loads.setHorizontalHeaderLabels(
            [tr("ui.fea." + key) for key in ("name", "type", "target", "values")]
        )
        for index, location in enumerate(ResultLocation):
            self.export_location.setItemText(
                index, tr("ui.fea.location_" + location.value)
            )
        self._update_display_fields()
        self._update_export_fields()
        self._update_cases()
        if self._status_key:
            self._set_status(self._status_key, **self._status_values)

    def apply_theme(self) -> None:
        """Apply the active theme to this view and its visualization resources."""
        self.viewport.apply_theme()
        self._render()

    def close_cleanup(self) -> None:
        """Return close cleanup."""
        if self.is_running():
            self._process.kill()
            self._process.waitForFinished()
        self.session.close()

    def clear_result(self) -> None:
        """Release the previous task's models, layers, edits and output."""
        self.session.close()
        self.session = FiniteElementSession()
        self._folder = ""
        self._layer_data.clear()
        self.layers.reset()
        self.cases = ()
        self.iterations.blockSignals(True)
        self.iterations.clear()
        self.iterations.blockSignals(False)
        self._loading = True
        self.loads.setRowCount(0)
        self._loading = False
        self.output.clear()
        self.status.clear()
        self._status_key = ""
        self._result_fields = None
        self.viewport.rebuild(lambda _plotter: None)
        self._update_buttons()
