"""Choose the saved iteration from which optimization should continue."""

from __future__ import annotations

from PySide6.QtWidgets import (
    QCheckBox,
    QComboBox,
    QDialog,
    QFormLayout,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QPushButton,
    QRadioButton,
    QSpinBox,
    QVBoxLayout,
)

from ..application.devices import detect_devices
from ..i18n import tr
from ..launcher import parse_run_options
from ..theme import theme_manager


class ContinueDialog(QDialog):
    """Choose the persisted iteration from which a result should resume."""

    def __init__(self, max_step: int, parent=None):
        """Initialize ContinueDialog and its configuration state.

        Args:
            max_step (int): Maximum completed iteration selectable in the result view.
            parent: Parent Qt widget; None creates a top-level widget.
        """
        super().__init__(parent)
        self.setWindowTitle(tr("ui.widgets.run_dialogs.continue_optimization"))
        self.setMinimumWidth(
            theme_manager.palette.layout.widgets.continue_dialog_minimum_width
        )
        layout = QVBoxLayout(self)
        layout.addWidget(
            QLabel(
                tr(
                    "ui.widgets.run_dialogs.the_result_has_reached_step_value_choose_where_to_resume",
                    value_0=max_step,
                )
            )
        )
        self.last_step = QRadioButton(
            tr("ui.widgets.run_dialogs.resume_from_the_last_step")
        )
        self.last_step.setChecked(True)
        self.chosen_step = QRadioButton(
            tr("ui.widgets.run_dialogs.resume_from_a_chosen_step")
        )
        self.step = QSpinBox()
        self.step.setRange(1, max(1, max_step))
        self.step.setValue(max(1, max_step))
        self.step.setEnabled(False)
        self.last_step.toggled.connect(
            lambda selected: self.step.setEnabled(not selected)
        )

        step_row = QHBoxLayout()
        step_row.addWidget(self.chosen_step)
        step_row.addWidget(self.step)
        layout.addWidget(self.last_step)
        layout.addLayout(step_row)

        form = QFormLayout()
        self.device = QComboBox()
        self.device.setEditable(True)
        self.device.addItems(detect_devices())
        self.workers = QLineEdit()
        self.workers.setPlaceholderText("cuda:0,cuda:1")
        self.iterations = QSpinBox()
        self.iterations.setRange(0, 2_147_483_647)
        self.iterations.setSpecialValueText(tr("ui.run.unlimited"))
        form.addRow(tr("ui.workbench.device"), self.device)
        form.addRow(tr("ui.run.workers"), self.workers)
        form.addRow(tr("ui.run.steps"), self.iterations)
        layout.addLayout(form)
        self.keep = QCheckBox(tr("ui.run.keep"))
        layout.addWidget(self.keep)
        note = QLabel(tr("ui.run.rewind"))
        note.setWordWrap(True)
        layout.addWidget(note)
        buttons = QHBoxLayout()
        accept = QPushButton(tr("ui.widgets.run_dialogs.continue"))
        accept.clicked.connect(self.accept)
        cancel = QPushButton(tr("ui.widgets.run_dialogs.cancel"))
        cancel.clicked.connect(self.reject)
        buttons.addStretch(1)
        buttons.addWidget(cancel)
        buttons.addWidget(accept)
        layout.addLayout(buttons)

    def target_iteration(self) -> int | None:
        """Return target iteration.

        Returns:
            int | None: Target iteration.
        """
        return self.step.value() if self.chosen_step.isChecked() else None

    def load_devices(self, folder: str) -> None:
        """Prefill the main and worker devices from the last run."""
        device, workers = parse_run_options(folder)
        self.device.setCurrentText(device)
        self.workers.setText(",".join(workers))

    def options(self) -> dict:
        """Return the selected command-line options for resuming this run."""
        return {
            "device": self.device.currentText().strip(),
            "solver_devices": [
                d.strip() for d in self.workers.text().split(",") if d.strip()
            ],
            "keep_original": self.keep.isChecked(),
            "iterations": self.iterations.value() or None,
        }
