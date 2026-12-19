"""Editor for ordered, weighted objective terms."""

from __future__ import annotations

import ast
import keyword
import re
from pathlib import Path
from textwrap import indent

from PySide6.QtCore import QEvent, QObject, QSignalBlocker, Qt, QTimer, Signal
from PySide6.QtGui import QAction
from PySide6.QtWidgets import (
    QCheckBox,
    QComboBox,
    QDoubleSpinBox,
    QFormLayout,
    QFrame,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QMenu,
    QMessageBox,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QToolButton,
    QVBoxLayout,
    QWidget,
    QWidgetAction,
)

from ...constants import CONSTANT
from ..application.expressions import remove_variables
from ..application.load_cases import remove_objectives, unused_cases
from ..codegen.snippets import CodeSnippet, callback_source, shared_fea_snippets
from ..i18n import localization, tr
from ..model.configuration import metric_term_config, objective_term_config
from ..model.node_types.loads import ReferencePointNode
from ..model.problem import ObjectiveNode, ProblemDefinition
from ..presentation.labels import component_title_text, node_title
from ..presentation.navigation import ObjectiveItemTreeNode
from ..refresh import RefreshContext
from ..theme import theme_manager
from .case_deletion import confirm_case_cleanup
from .codeeditor import CodeEditor
from .collection_controls import CollectionHeader, ItemActions, set_card_selected
from .file_dialogs import choose_open_file
from .template_insert_dialog import TemplateInsertDialog
from .workspace_objective import WorkspaceObjectiveEditor


class JacobianLoadSelector(QToolButton):
    """Multi-select the parameterized loads whose Jacobians are required."""

    selectionChanged = Signal()

    def __init__(self, parent: QWidget | None = None) -> None:
        """Initialize JacobianLoadSelector and its configuration state.

        Args:
            parent (QWidget | None): Parent Qt widget; None creates a top-level widget.
        """
        super().__init__(parent)
        self._load_names: list[str] = []
        self._checks: dict[str, QCheckBox] = {}
        self._menu = QMenu(self)
        self.setMenu(self._menu)
        self.setPopupMode(QToolButton.ToolButtonPopupMode.InstantPopup)
        self.setProperty("menuButton", True)
        self.setFixedHeight(
            theme_manager.palette.layout.widgets.objective_selector_height
        )
        self._update_summary()

    def set_loads(
        self,
        load_names: list[str],
        selected_names: list[str],
        titles: dict[str, str] | None = None,
        required_names: set[str] | None = None,
    ) -> None:
        """Set loads.

        Args:
            load_names (list[str]): Registered load-component names whose parameter derivatives are
                required.
            selected_names (list[str]): Names selected in the current control.
            titles (dict[str, str] | None): Localized headings aligned with the displayed fields.
            required_names (set[str] | None): Load-case or definition names that must remain
                present.
        """
        self._load_names = list(dict.fromkeys(name for name in load_names if name))
        required = required_names or set()
        selected = set(selected_names) | required
        self._menu.clear()
        self._checks.clear()
        for name in self._load_names:
            check = QCheckBox((titles or {}).get(name, name), self._menu)
            check.setChecked(name in selected)
            check.setEnabled(name not in required)
            check.toggled.connect(self._selection_changed)
            action = QWidgetAction(self._menu)
            action.setDefaultWidget(check)
            self._menu.addAction(action)
            self._checks[name] = check
        self.setEnabled(bool(self._load_names))
        self._update_summary()

    def selected_names(self) -> list[str]:
        """Return selected names.

        Returns:
            list[str]: Selected names.
        """
        return [name for name in self._load_names if self._checks[name].isChecked()]

    def select_names(self, names: list[str]) -> None:
        """Synchronize the selector after an edit that already updates the model."""
        with QSignalBlocker(self):
            for name, check in self._checks.items():
                check.setChecked(name in names)

    def _selection_changed(self) -> None:
        self._update_summary()
        self.selectionChanged.emit()

    def _update_summary(self) -> None:
        selected = self.selected_names()
        if not self._load_names:
            self.setText(tr("ui.widgets.objective_editor.no_parameterized_loads"))
            self.setToolTip(
                tr("ui.widgets.objective_editor.add_a_load_with_an_amplitude_first")
            )
        elif not selected:
            self.setText(tr("ui.widgets.objective_editor.none_selected"))
            self.setToolTip(
                tr("ui.widgets.objective_editor.select_loads_requiring_jacobians")
            )
        else:
            self.setText(
                tr(
                    "ui.widgets.objective_editor.value_value_selected",
                    value_0=len(selected),
                    value_1=len(self._load_names),
                )
            )
            self.setToolTip("\n".join(self._checks[name].text() for name in selected))


def _label(key: str) -> str:
    return tr(f"ui.widgets.objective_editor.{key}")


def _displacement_fields(
    form: QFormLayout, problem: ProblemDefinition, item: dict, *, variable: bool = False
) -> dict[str, QComboBox]:
    """Create the shared reference point, load case and component selectors.

    Args:
        form: Container for the three selectors.
        problem: Current model supplying possible choices.
        item: Displacement variable, weighted term or metric.
        variable: Select the variable schema's shorter key names.

    Returns:
        The controls indexed by their serialized keys.
    """
    fields = {}
    for key, title, prompt, choices in (
        (
            "reference_point" if variable else "reference_point_name",
            "reference_point",
            "select_reference_point",
            [(name, name) for name in problem.reference_point_names()],
        ),
        (
            "step" if variable else "step_name",
            "load_case",
            "select_load_case",
            [(name, name) for name in problem.steps.step_values],
        ),
        (
            "component",
            "displacement_component",
            "select_component",
            [
                (_label(f"component_{code}"), code)
                for code, _ in CONSTANT.UI.OBJECTIVE.DISPLACEMENT_COMPONENTS
            ],
        ),
    ):
        combo = QComboBox()
        combo.addItem(_label(prompt), None if key == "step_name" else "")
        for text, data in choices:
            combo.addItem(text, data)
        combo.setCurrentIndex(max(0, combo.findData(item.get(key))))
        form.addRow(_label(title), combo)
        fields[key] = combo
    return fields


class VariableEditor(QWidget):
    """Edit the kernel's signed sum and named Python or displacement responses."""

    changed = Signal()

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self._signature = None
        self._layout = QVBoxLayout(self)
        self._layout.setContentsMargins(*theme_manager.palette.layout.zero_margins)
        self._title = QLabel()
        self.expression = QLineEdit()
        self.expression.textEdited.connect(self._expression_changed)
        form = QFormLayout()
        form.addRow(self._title, self.expression)
        self._layout.addLayout(form)
        self._hint = QLabel()
        self._hint.setWordWrap(True)
        self._hint.setProperty("textRole", "muted")
        self._layout.addWidget(self._hint)
        self._menu = QMenu(self)
        self._displacement = self._menu.addAction("")
        self._displacement.triggered.connect(lambda: self._add("displacement"))
        self._python = self._menu.addAction("")
        self._python.triggered.connect(lambda: self._add("python"))
        self._header = CollectionHeader("", menu=self._menu)
        self._layout.addWidget(self._header)
        self._cards = QVBoxLayout()
        self._layout.addLayout(self._cards)

    def set_problem(self, problem: ProblemDefinition) -> None:
        """Keep source editor focus while the surrounding definition refreshes.

        Args:
            problem: Active task with a variable-based objective.

        Returns:
            None. Cards are recreated only after a structural change.
        """
        self._problem = problem
        self._function = problem.objective.objective_function
        self._variables = self._function["variables"]
        if self.expression.text() != self._function["expression"]:
            self.expression.setText(self._function["expression"])
        signature = (
            id(self._function),
            localization.locale,
            tuple(problem.reference_point_names()),
            tuple(problem.steps.step_values),
            tuple(
                (node.name, node.num_values) for node in problem.amplitude_components()
            ),
            tuple(
                (name, id(var), var["type"], var.get("file"))
                for name, var in self._variables.items()
            ),
        )
        if self._signature == signature:
            return
        self._signature = signature
        self._title.setText(_label("expression"))
        self._hint.setText(_label("expression_help"))
        self._header.title.setText(_label("variables"))
        self._displacement.setText(_label("displacement_term"))
        self._python.setText(_label("python_variable"))
        while self._cards.count():
            widget = self._cards.takeAt(0).widget()
            widget.hide()
            widget.deleteLater()
        for index, (name, variable) in enumerate(self._variables.items()):
            self._cards.addWidget(self._card(index, name, variable))

    def _refresh(self):
        self.set_problem(self._problem)
        self.changed.emit()

    def _expression_changed(self, value):
        self._function["expression"] = value
        self.changed.emit()

    def _initial_script(self):
        step = next(iter(self._problem.steps.step_values), "")
        point = next(iter(self._problem.reference_point_names()), "")
        return callback_source(
            "evaluate",
            f"state = states[{step!r}]\n"
            "assembly = state.apply()\n"
            f"begin, _ = assembly.get_rgc_slice({point!r})\n"
            "return assembly.gc_to_rgc(state.gc)[begin]\n",
        )

    def _add(self, kind):
        number = 1
        while f"v{number}" in self._variables:
            number += 1
        name = f"v{number}"
        step = next(iter(self._problem.steps.step_values), "")
        point = next(iter(self._problem.reference_point_names()), "")
        if kind == "displacement":
            variable = {
                "type": kind,
                "step": step,
                "reference_point": point,
                "component": "ux",
            }
        else:
            variable = {
                "type": kind,
                "function": "evaluate",
                "source": self._initial_script(),
                "steps": [step] if step else [],
                "loads": [],
            }
        self._variables[name] = variable
        self._function["expression"] = " + ".join(
            filter(None, (self._function["expression"].strip(), name))
        )
        self._refresh()

    def _remove(self, name):
        remove_variables(self._function, {name})
        self._refresh()

    def _rename(self, old, editor):
        new = editor.text().strip()
        if new == old or old not in self._variables:
            return
        if new in self._variables or not re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]*", new):
            editor.setText(old)
            QMessageBox.warning(
                self, _label("variable_name"), _label("variable_name_error")
            )
            return
        self._function["variables"] = {
            new if key == old else key: value for key, value in self._variables.items()
        }
        self._function["expression"] = re.sub(
            rf"\b{re.escape(old)}\b", new, self._function["expression"]
        )
        self._refresh()

    def _set(self, variable, key, value):
        if variable.get(key) != value:
            variable[key] = value
            self.changed.emit()

    def _card(self, index, name, variable):
        python = variable["type"] == "python"
        card = QGroupBox(_label("python_variable" if python else "displacement_term"))
        layout = QVBoxLayout(card)
        layout.addWidget(
            ItemActions(index, len(self._variables), lambda: self._remove(name))
        )
        form = QFormLayout()
        layout.addLayout(form)
        identifier = QLineEdit(name)
        identifier.editingFinished.connect(lambda: self._rename(name, identifier))
        form.addRow(_label("variable_name"), identifier)
        if python:
            self._python_fields(form, layout, variable)
        else:
            for key, combo in _displacement_fields(
                form, self._problem, variable, variable=True
            ).items():
                combo.currentIndexChanged.connect(
                    lambda _, field=key, control=combo: self._set(
                        variable, field, control.currentData()
                    )
                )
        return card

    def _python_fields(self, form, layout, variable):
        function = QLineEdit(variable.get("function", ""))
        function.textEdited.connect(
            lambda name: self._set(variable, "function", name.strip())
        )
        form.addRow(_label("function"), function)
        cases = JacobianLoadSelector()
        steps = list(self._problem.steps.step_values)
        cases.set_loads(steps, variable["steps"])
        if not steps:
            cases.setText(_label("no_load_cases"))
        cases.setToolTip(_label("load_cases"))
        cases.selectionChanged.connect(
            lambda: self._set(variable, "steps", cases.selected_names())
        )
        form.addRow(_label("load_cases"), cases)
        loads = JacobianLoadSelector()
        pairs = {
            f"{node.name}[{i}]": [node.name, i]
            for node in self._problem.amplitude_components()
            for i in range(node.num_values)
        }
        loads.set_loads(list(pairs), [f"{name}[{i}]" for name, i in variable["loads"]])
        loads.selectionChanged.connect(
            lambda: self._set(
                variable, "loads", [pairs[key] for key in loads.selected_names()]
            )
        )
        form.addRow(_label("load_components"), loads)
        row = QHBoxLayout()
        choose = QPushButton(_label("select_python"))
        choose.clicked.connect(lambda: self._select_script(variable))
        if "file" in variable:
            path = QLineEdit(variable["file"])
            path.setReadOnly(True)
            path.setToolTip(path.text())
            row.addWidget(path, 1)
        row.addWidget(choose)
        layout.addLayout(row)
        if "file" in variable:
            embed = QPushButton(_label("embed"))
            embed.clicked.connect(lambda: self._embed_script(variable))
            row.addWidget(embed)
        else:
            editor = CodeEditor(
                _label("source"),
                completion_context="_objective_function",
                completion_problem=self._problem,
            )
            editor.set_body(variable["source"])
            editor.edit.textChanged.connect(
                lambda: self._set(variable, "source", editor.body())
            )
            picker = QComboBox()
            picker.setSizeAdjustPolicy(
                QComboBox.SizeAdjustPolicy.AdjustToMinimumContentsLengthWithIcon
            )
            for snippet in shared_fea_snippets():
                picker.addItem(tr(snippet.name_key), snippet)
            insert = QPushButton(_label("insert_snippet"))
            insert.clicked.connect(
                lambda: self._insert_template(
                    picker.currentData(), variable, editor, cases, loads
                )
            )
            controls = QHBoxLayout()
            controls.addWidget(QLabel(_label("template")))
            controls.addWidget(picker, 1)
            controls.addWidget(insert)
            layout.addLayout(controls)
            layout.addWidget(editor)

    def _insert_template(
        self,
        snippet: CodeSnippet,
        variable: dict,
        editor: CodeEditor,
        cases: JacobianLoadSelector,
        loads: JacobianLoadSelector,
    ) -> None:
        """Fill the starter script or insert a response before a callback statement."""
        dialog = TemplateInsertDialog(snippet, self._problem, self)
        accepted = dialog.exec()
        dialog.deleteLater()
        if not accepted:
            return
        values = dialog.parameter_values()
        cursor = editor.edit.textCursor()
        body = editor.body()
        function = variable["function"]
        if (
            not body.strip()
            and function.isidentifier()
            and not keyword.iskeyword(function)
        ) or (function == "evaluate" and body == self._initial_script()):
            cursor.select(cursor.SelectionType.Document)
            source = snippet.script(values, function)
        else:
            try:
                callback = next(
                    node
                    for node in ast.parse(body).body
                    if isinstance(node, ast.FunctionDef) and node.name == function
                )
                states = (callback.args.posonlyargs + callback.args.args)[0].arg
            except (SyntaxError, ValueError, StopIteration, IndexError):
                QMessageBox.warning(
                    self, _label("template"), _label("template_callback")
                )
                return
            # Use a statement boundary even if the cursor is inside a multiline expression.
            line = cursor.blockNumber() + 1
            statements = callback.body
            if len(statements) > 1 and ast.get_docstring(callback) is not None:
                statements = statements[1:]
            target = next(
                (node for node in statements if node.end_lineno >= line), statements[-1]
            )
            decorators = getattr(target, "decorator_list", ())
            row = decorators[0].lineno if decorators else target.lineno
            block = editor.edit.document().findBlockByNumber(row - 1)
            prefix = block.text()[: target.col_offset]
            if not prefix.isspace():
                QMessageBox.warning(
                    self, _label("template"), _label("template_callback")
                )
                return
            cursor.setPosition(block.position())
            source = indent(snippet.render(values, states), prefix)

        # Update both selectors before textChanged publishes the edited variable.
        step = values["step_name"]
        if step not in variable["steps"]:
            variable["steps"].append(step)
            cases.select_names(variable["steps"])
        if "force_load_name" in values:
            for name in (values["force_load_name"], values["moment_load_name"]):
                for i in range(3):
                    if [name, i] not in variable["loads"]:
                        variable["loads"].append([name, i])
            loads.select_names([f"{name}[{i}]" for name, i in variable["loads"]])
        editor.edit.setTextCursor(cursor)
        editor.insert_snippet(source)

    def _select_script(self, variable):
        path = choose_open_file(
            self, _label("select_python"), variable.get("file", ""), "Python (*.py)"
        )
        if not path:
            return
        if (
            variable.get("source")
            and QMessageBox.question(
                self, _label("python_variable"), _label("overwrite_source")
            )
            != QMessageBox.StandardButton.Yes
        ):
            return
        variable.pop("source", None)
        variable["file"] = path
        self._refresh()

    def _embed_script(self, variable):
        try:
            source = Path(variable["file"]).read_text(encoding="utf-8")
        except (OSError, UnicodeError) as error:
            QMessageBox.warning(self, _label("python_variable"), str(error))
            return
        del variable["file"]
        variable["source"] = source
        self._refresh()


class ObjectiveEditor(QWidget):
    """Manage an ordered sum of built-in and user-defined objective terms."""

    changed = Signal(object)
    activated = Signal(object)

    def __init__(self, parent=None):
        """Initialize ObjectiveEditor and its configuration state.

        Args:
            parent: Parent Qt widget; None creates a top-level widget.
        """
        super().__init__(parent)
        outer_layout = QVBoxLayout(self)
        outer_layout.setContentsMargins(*theme_manager.palette.layout.zero_margins)
        self._page_scroll = QScrollArea(self)
        self._page_scroll.setWidgetResizable(True)
        self._page_scroll.setFrameShape(QFrame.Shape.NoFrame)
        self._page_scroll.setHorizontalScrollBarPolicy(
            Qt.ScrollBarPolicy.ScrollBarAlwaysOff
        )
        content = QWidget()
        layout = QVBoxLayout(content)
        layout.setContentsMargins(*theme_manager.palette.layout.zero_margins)
        outer_layout.addWidget(self._page_scroll)

        self._heading = QLabel()
        self._heading.setProperty("textRole", "sectionHeading")
        layout.addWidget(self._heading)

        self.mode = QComboBox()
        self.mode.addItems(["", ""])
        self.mode.currentIndexChanged.connect(self._switch_mode)
        self._mode_label = QLabel()
        mode_form = QFormLayout()
        mode_form.addRow(self._mode_label, self.mode)
        layout.addLayout(mode_form)
        self.variables = VariableEditor()
        self.variables.changed.connect(lambda: self.changed.emit(self._obj))
        layout.addWidget(self.variables)
        self._weighted = QWidget()
        layout.addWidget(self._weighted)
        layout.addStretch(1)
        layout = QVBoxLayout(self._weighted)
        layout.setContentsMargins(*theme_manager.palette.layout.zero_margins)
        self.jacobian_loads = JacobianLoadSelector()
        self.jacobian_loads.selectionChanged.connect(self._save_jacobian)
        form = QFormLayout()
        self._jacobian_label = QLabel()
        form.addRow(self._jacobian_label, self.jacobian_loads)
        layout.addLayout(form)

        self._add_menu = QMenu(self)
        self._add_actions: list[tuple[QAction, str]] = []
        for label_key, term_type in (
            ("displacement_term", CONSTANT.UI.OBJECTIVE.TYPE_DISPLACEMENT),
            ("workspace_term", CONSTANT.UI.OBJECTIVE.TYPE_WORKSPACE),
        ):
            action = QAction(
                tr(f"ui.widgets.objective_editor.{label_key}"), self._add_menu
            )
            self._add_menu.addAction(action)
            self._add_actions.append((action, label_key))
            action.triggered.connect(
                lambda _checked=False, selected_type=term_type: self._add_term(
                    selected_type
                )
            )
        self._term_header = CollectionHeader(
            tr("ui.widgets.objective_editor.objective_terms"), menu=self._add_menu
        )
        layout.addWidget(self._term_header)

        self._hint = QLabel()
        self._hint.setWordWrap(True)
        self._hint.setProperty("textRole", "muted")
        layout.addWidget(self._hint)

        body = QWidget()
        body.setSizePolicy(QSizePolicy.Policy.Preferred, QSizePolicy.Policy.Maximum)
        self._term_layout = QVBoxLayout(body)
        self._term_layout.setContentsMargins(
            *theme_manager.palette.layout.widgets.collection_contents_margins
        )
        self._term_layout.setSpacing(
            theme_manager.palette.layout.widgets.collection_spacing
        )
        self._term_layout.addStretch(1)
        layout.addWidget(body)

        self.metrics_group = QGroupBox()
        metrics_layout = QVBoxLayout(self.metrics_group)
        self._metric_menu = QMenu(self)
        self._metric_actions: list[tuple[QAction, str]] = []
        for label_key, metric_type in (
            ("displacement_metric", CONSTANT.UI.METRIC.TYPE_DISPLACEMENT),
        ):
            action = QAction(
                tr(f"ui.widgets.objective_editor.{label_key}"), self._metric_menu
            )
            self._metric_menu.addAction(action)
            self._metric_actions.append((action, label_key))
            action.triggered.connect(
                lambda _checked=False, selected_type=metric_type: self._add_metric(
                    selected_type
                )
            )
        self._metric_header = CollectionHeader(
            tr("ui.widgets.objective_editor.metric_terms"), menu=self._metric_menu
        )
        metrics_layout.addWidget(self._metric_header)
        self._metric_hint = QLabel()
        self._metric_hint.setWordWrap(True)
        self._metric_hint.setProperty("textRole", "muted")
        metrics_layout.addWidget(self._metric_hint)

        metric_body = QWidget()
        metric_body.setSizePolicy(
            QSizePolicy.Policy.Preferred, QSizePolicy.Policy.Maximum
        )
        self._metric_layout = QVBoxLayout(metric_body)
        self._metric_layout.setContentsMargins(
            *theme_manager.palette.layout.widgets.collection_contents_margins
        )
        self._metric_layout.setSpacing(
            theme_manager.palette.layout.widgets.collection_spacing
        )
        self._metric_layout.addStretch(1)
        metrics_layout.addWidget(metric_body)
        layout.addWidget(self.metrics_group)
        layout.addStretch(1)
        self._page_scroll.setWidget(content)

        self._obj: ObjectiveNode | None = None
        self._problem: ProblemDefinition | None = None
        self._loading = False
        self._term_signature: tuple[object, ...] | None = None
        self._term_fields: list[dict[str, QWidget]] = []
        self._term_cards: list[QGroupBox] = []
        self._metric_signature: tuple[object, ...] | None = None
        self._metric_fields: list[dict[str, QWidget]] = []
        self._metric_cards: list[QGroupBox] = []
        self._focus_node: ObjectiveItemTreeNode | None = None
        self._term_focus_targets: dict[QWidget, ObjectiveItemTreeNode] = {}
        self._metric_focus_targets: dict[QWidget, ObjectiveItemTreeNode] = {}

    def set_problem(
        self,
        problem: ProblemDefinition,
        focus: ObjectiveItemTreeNode | None = None,
        *,
        scroll_to_focus: bool = True,
    ) -> None:
        """Bind the current definition and synchronize the available selections.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
            focus (ObjectiveItemTreeNode | None): Node or field to focus after synchronizing the
                editor.
            scroll_to_focus (bool): Scroll the editor to the selected item after rebuilding it when
                True.
        """
        self._problem = problem
        self._obj = problem.objective
        self._focus_node = focus
        self._mode_label.setText(_label("mode"))
        self.mode.setItemText(0, _label("weighted_terms"))
        self.mode.setItemText(1, _label("named_expression"))
        native = self._obj is not None and self._obj.objective_function is not None
        with QSignalBlocker(self.mode):
            self.mode.setCurrentIndex(int(native))
        self.variables.setVisible(native)
        self._weighted.setVisible(not native)
        if native:
            self.variables.set_problem(problem)
        self._heading.setText(
            node_title(problem, self._obj) if self._obj is not None else ""
        )
        self._term_header.title.setText(
            tr("ui.widgets.objective_editor.objective_terms")
        )
        self._metric_header.title.setText(
            tr("ui.widgets.objective_editor.metric_terms")
        )
        self._jacobian_label.setText(tr("ui.widgets.objective_editor.jacobian_needed"))
        for action, label_key in self._add_actions:
            action.setText(tr(f"ui.widgets.objective_editor.{label_key}"))
        self._term_header.add_button.setMenu(self._add_menu)
        self.metrics_group.setTitle(
            tr("ui.widgets.objective_editor.additional_metrics")
        )
        for action, label_key in self._metric_actions:
            action.setText(tr(f"ui.widgets.objective_editor.{label_key}"))
        self._metric_header.add_button.setMenu(self._metric_menu)

        self._loading = True
        try:
            if self._obj is not None:
                amplitude_components = problem.amplitude_components()
                workspace_loads = {
                    name
                    for term in self._obj.objective_terms
                    if term.get("type") == CONSTANT.UI.OBJECTIVE.TYPE_WORKSPACE
                    for entry in term.get("inputs", [])
                    for name, _index in entry["parameters"]
                }
                self.jacobian_loads.set_loads(
                    [component.name for component in amplitude_components],
                    [component.name for component in self._obj.jacobian_needed],
                    {
                        component.name: component_title_text(component)
                        for component in amplitude_components
                    },
                    required_names=workspace_loads,
                )
            else:
                self.jacobian_loads.set_loads([], [])
            self._sync_terms()
            self._sync_metrics()
        finally:
            self._loading = False
        self._focus_selection(scroll=scroll_to_focus)

    def _switch_mode(self, mode: int) -> None:
        obj = self._obj
        if obj is None or (obj.objective_function is not None) == bool(mode):
            return
        if mode:
            populated = bool(
                obj.objective_terms or obj.metrics_terms or obj.jacobian_needed
            )
        else:
            populated = bool(
                obj.objective_function["variables"]
                or obj.objective_function["expression"]
            )
        if (
            populated
            and QMessageBox.question(self, _label("mode"), _label("mode_change"))
            != QMessageBox.StandardButton.Yes
        ):
            with QSignalBlocker(self.mode):
                self.mode.setCurrentIndex(1 - mode)
            return
        obj.objective_function = {"variables": {}, "expression": ""} if mode else None
        obj.objective_terms.clear()
        obj.metrics_terms.clear()
        obj.jacobian_needed.clear()
        self.set_problem(self._problem)
        self.changed.emit(obj)

    def refresh_ui(self, context: RefreshContext) -> None:
        """Synchronize the view with the committed definition and refresh context.

        Args:
            context (RefreshContext): Committed definition, active selection, and domain-change
                flags for this UI refresh.
        """
        selected = (
            context.selected
            if isinstance(context.selected, ObjectiveItemTreeNode)
            else self._focus_node
        )
        self.set_problem(context.problem, selected, scroll_to_focus=False)

    def _focus_selection(self, *, scroll: bool) -> None:
        focus = self._focus_node
        for card in self._term_cards:
            set_card_selected(card, False)
        for card in self._metric_cards:
            set_card_selected(card, False)
        if focus is None or focus.objective_parent is not self._obj:
            return
        cards = (
            self._term_cards if focus.category == "objective" else self._metric_cards
        )
        if not 0 <= focus.index < len(cards):
            return
        card = cards[focus.index]
        set_card_selected(card, True)
        if scroll:
            QTimer.singleShot(
                0,
                lambda target=card: self._page_scroll.ensureWidgetVisible(target, 8, 8),
            )

    def eventFilter(self, watched: QObject, event: QEvent) -> bool:
        """Handle relevant input events before the receiving Qt object processes them.

        Args:
            watched (QObject): Qt object receiving the filtered event.
            event (QEvent): Qt event delivered to this widget or event filter.

        Returns:
            bool: Handle relevant input events before the receiving Qt object processes them.
        """
        if event.type() == QEvent.Type.FocusIn and isinstance(watched, QWidget):
            target = self._term_focus_targets.get(watched)
            if target is None:
                target = self._metric_focus_targets.get(watched)
            if target is not None:
                self.activated.emit(target)
        return super().eventFilter(watched, event)

    def _track_focus(
        self,
        widget: QWidget,
        target: ObjectiveItemTreeNode,
        focus_targets: dict[QWidget, ObjectiveItemTreeNode],
    ) -> None:
        for child in (widget, *widget.findChildren(QWidget)):
            child.installEventFilter(self)
            focus_targets[child] = target

    def _reference_points(self) -> list[ReferencePointNode]:
        if self._problem is None:
            return []
        return [
            item
            for item in self._problem.fea_components()
            if isinstance(item, ReferencePointNode) and item.name
        ]

    def _sync_terms(self) -> None:
        terms = self._obj.objective_terms if self._obj is not None else []
        signature = (
            id(self._obj),
            localization.locale,
            tuple(point.name for point in self._reference_points()),
            tuple(
                (load.name, load.num_values)
                for load in self._problem.amplitude_components()
            )
            if self._problem
            else (),
            tuple(self._problem.steps.step_values)
            if self._problem and self._problem.steps
            else (),
            tuple(
                (
                    term.get("type"),
                    term.get("direction", CONSTANT.UI.OBJECTIVE.DEFAULT_DIRECTION),
                )
                for term in terms
            ),
        )
        self._term_header.add_button.setEnabled(self._obj is not None)
        if signature != self._term_signature:
            self._term_signature = signature
            self._rebuild_terms()
        else:
            self._update_term_controls()

        if self._obj is None:
            self._hint.setText("")
        elif not terms:
            self._hint.setText(tr("ui.widgets.objective_editor.add_an_objective_term"))
        elif not self._reference_points():
            self._hint.setText(
                tr("ui.widgets.objective_editor.add_reference_point_for_displacement")
            )
        else:
            self._hint.setText(
                tr("ui.widgets.objective_editor.weighted_sum_description")
            )

    def _sync_metrics(self) -> None:
        metrics = self._obj.metrics_terms if self._obj is not None else []
        signature = (
            id(self._obj),
            localization.locale,
            tuple(point.name for point in self._reference_points()),
            tuple(
                (load.name, load.num_values)
                for load in self._problem.amplitude_components()
            )
            if self._problem
            else (),
            tuple(self._problem.steps.step_values)
            if self._problem and self._problem.steps
            else (),
            tuple((metric.get("type"), metric.get("name")) for metric in metrics),
        )
        self._metric_header.add_button.setEnabled(self._obj is not None)
        if signature != self._metric_signature:
            self._metric_signature = signature
            self._rebuild_metrics()
        else:
            self._update_metric_controls()

        if not metrics:
            self._metric_hint.setText(
                tr("ui.widgets.objective_editor.add_a_metric_term")
            )
        else:
            self._metric_hint.setText(
                tr("ui.widgets.objective_editor.metric_description")
            )

    def _rebuild_metrics(self) -> None:
        while self._metric_layout.count():
            item = self._metric_layout.takeAt(0)
            widget = item.widget()
            if widget is not None:
                widget.deleteLater()
        self._metric_fields.clear()
        self._metric_cards.clear()
        self._metric_focus_targets.clear()
        metrics = self._obj.metrics_terms if self._obj is not None else []
        if not metrics:
            self._metric_layout.addWidget(
                QLabel(tr("ui.widgets.objective_editor.no_metric_terms"))
            )
        else:
            for index, metric in enumerate(metrics):
                card = self._metric_card(index, metric)
                self._metric_cards.append(card)
                self._metric_layout.addWidget(card)
        self._metric_layout.addStretch(1)
        self._focus_selection(scroll=False)

    def _metric_card(self, index: int, metric: dict) -> QGroupBox:
        assert self._obj is not None
        metric_type = str(metric.get("type") or CONSTANT.UI.METRIC.DEFAULT_TYPE)
        title_key = {
            CONSTANT.UI.METRIC.TYPE_DISPLACEMENT: "displacement_metric",
        }.get(metric_type, "metric_term")
        name = str(metric.get("name") or index)
        card = QGroupBox(f"{name}. {tr(f'ui.widgets.objective_editor.{title_key}')}")
        layout = QVBoxLayout(card)
        actions = ItemActions(
            index,
            len(self._obj.metrics_terms),
            lambda item=index: self._remove_metric(item),
            lambda delta, item=index: self._move_metric(item, delta),
        )
        layout.addWidget(actions)

        fields: dict[str, QWidget] = {}
        name_form = QFormLayout()
        name_edit = QLineEdit(str(metric.get("name") or ""))
        name_edit.setPlaceholderText(str(index))
        name_form.addRow(tr("ui.widgets.objective_editor.metric_name"), name_edit)
        layout.addLayout(name_form)
        fields["name"] = name_edit
        name_edit.editingFinished.connect(
            lambda item=index, control=name_edit: self._update_metric(
                item, "name", control.text().strip()
            )
        )
        if metric_type == CONSTANT.UI.METRIC.TYPE_DISPLACEMENT:
            form = QFormLayout()
            fields.update(_displacement_fields(form, self._problem, metric))
            layout.addLayout(form)

        self._metric_fields.append(fields)
        target = ObjectiveItemTreeNode(self._obj, "metric", index, metric)
        self._track_focus(actions, target, self._metric_focus_targets)
        for widget in fields.values():
            self._track_focus(widget, target, self._metric_focus_targets)
        for key, widget in fields.items():
            if isinstance(widget, QComboBox):
                widget.currentIndexChanged.connect(
                    lambda _index, item=index, field=key, control=widget: (
                        self._update_metric(item, field, control.currentData())
                    )
                )
        return card

    def _update_metric_controls(self) -> None:
        if self._obj is None:
            return
        for index, fields in enumerate(self._metric_fields):
            if index >= len(self._obj.metrics_terms):
                break
            metric = self._obj.metrics_terms[index]
            for key, widget in fields.items():
                if widget.hasFocus():
                    continue
                if isinstance(widget, QComboBox):
                    with QSignalBlocker(widget):
                        self._set_combo_value(widget, metric.get(key))
                elif isinstance(widget, QLineEdit):
                    with QSignalBlocker(widget):
                        widget.setText(str(metric.get(key) or ""))

    def _update_metric(self, index: int, key: str, value: object) -> None:
        if self._loading or self._obj is None:
            return
        if not 0 <= index < len(self._obj.metrics_terms):
            return
        if key == "step_name":
            value = str(value) if value is not None else None
        else:
            value = str(value or "")
        metric = self._obj.metrics_terms[index]
        if metric.get(key) == value:
            return
        metric[key] = value
        self.changed.emit(self._obj)

    def _add_metric(self, metric_type: str) -> None:
        if self._obj is None:
            return
        metric = metric_term_config(metric_type)
        self._obj.metrics_terms.append(metric)
        self._metric_signature = None
        self._sync_metrics()
        self.changed.emit(self._obj)

    def _remove_metric(self, index: int) -> None:
        if self._obj is None:
            return
        if not self._delete_terms([self._obj.metrics_terms[index]]):
            return
        self._metric_signature = None
        self._sync_metrics()
        self.changed.emit(self._obj)

    def _move_metric(self, index: int, delta: int) -> None:
        if self._obj is None:
            return
        metrics = self._obj.metrics_terms
        destination = index + delta
        if not 0 <= destination < len(metrics):
            return
        metrics[index], metrics[destination] = metrics[destination], metrics[index]
        self._metric_signature = None
        self._sync_metrics()
        self.changed.emit(self._obj)

    def _rebuild_terms(self) -> None:
        while self._term_layout.count():
            item = self._term_layout.takeAt(0)
            widget = item.widget()
            if widget is not None:
                widget.deleteLater()
        self._term_fields.clear()
        self._term_cards.clear()
        self._term_focus_targets.clear()
        terms = self._obj.objective_terms if self._obj is not None else []
        if not terms:
            self._term_layout.addWidget(
                QLabel(tr("ui.widgets.objective_editor.no_objective_terms"))
            )
        else:
            for index, term in enumerate(terms):
                card = self._term_card(index, term)
                self._term_cards.append(card)
                self._term_layout.addWidget(card)
        self._term_layout.addStretch(1)
        self._focus_selection(scroll=False)

    def _term_card(self, index: int, term: dict) -> QGroupBox:
        assert self._obj is not None
        term_type = str(term.get("type") or CONSTANT.UI.OBJECTIVE.DEFAULT_TYPE)
        title_key = {
            CONSTANT.UI.OBJECTIVE.TYPE_DISPLACEMENT: "displacement_term",
            CONSTANT.UI.OBJECTIVE.TYPE_WORKSPACE: "workspace_term",
        }.get(term_type, "objective_term")
        card = QGroupBox(f"{index}. {tr(f'ui.widgets.objective_editor.{title_key}')}")
        layout = QVBoxLayout(card)
        actions = ItemActions(
            index,
            len(self._obj.objective_terms),
            lambda item=index: self._remove_term(item),
            lambda delta, item=index: self._move_term(item, delta),
        )
        layout.addWidget(actions)

        form = QFormLayout()
        fields: dict[str, QWidget] = {}
        if term_type == CONSTANT.UI.OBJECTIVE.TYPE_DISPLACEMENT:
            direction = QComboBox()
            for label_key, value in (
                ("direction_target", CONSTANT.UI.OBJECTIVE.DIRECTION_TARGET),
                ("direction_maximize", CONSTANT.UI.OBJECTIVE.DIRECTION_MAXIMIZE),
                ("direction_minimize", CONSTANT.UI.OBJECTIVE.DIRECTION_MINIMIZE),
            ):
                direction.addItem(tr(f"ui.widgets.objective_editor.{label_key}"), value)
            self._set_combo_value(
                direction,
                term.get("direction", CONSTANT.UI.OBJECTIVE.DEFAULT_DIRECTION),
            )
            form.addRow(tr("ui.widgets.objective_editor.direction"), direction)
            fields["direction"] = direction

            fields.update(_displacement_fields(form, self._problem, term))

        displacement_target = (
            term_type == CONSTANT.UI.OBJECTIVE.TYPE_DISPLACEMENT
            and term.get("direction", CONSTANT.UI.OBJECTIVE.DEFAULT_DIRECTION)
            == CONSTANT.UI.OBJECTIVE.DIRECTION_TARGET
        )
        if displacement_target:
            target = self._numeric_field(
                CONSTANT.UI.OBJECTIVE.TARGET_MINIMUM,
                CONSTANT.UI.OBJECTIVE.TARGET_MAXIMUM,
                term.get("target", CONSTANT.UI.OBJECTIVE.DEFAULT_TARGET),
            )
            target_label = (
                "displacement_target_value"
                if term_type == CONSTANT.UI.OBJECTIVE.TYPE_DISPLACEMENT
                else "target_value"
            )
            form.addRow(tr(f"ui.widgets.objective_editor.{target_label}"), target)
            fields["target"] = target

        weight = self._numeric_field(
            CONSTANT.UI.OBJECTIVE.WEIGHT_MINIMUM,
            CONSTANT.UI.OBJECTIVE.WEIGHT_MAXIMUM,
            term.get("weight", CONSTANT.UI.OBJECTIVE.DEFAULT_WEIGHT),
        )
        form.addRow(tr("ui.widgets.objective_editor.weight"), weight)
        fields["weight"] = weight
        layout.addLayout(form)

        if (
            term_type == CONSTANT.UI.OBJECTIVE.TYPE_WORKSPACE
            and self._problem is not None
        ):
            workspace = WorkspaceObjectiveEditor(term, self._problem)
            workspace.changed.connect(lambda: self.changed.emit(self._obj))
            layout.addWidget(workspace)
            fields["workspace"] = workspace

        self._term_fields.append(fields)
        target = ObjectiveItemTreeNode(self._obj, "objective", index, term)
        self._track_focus(actions, target, self._term_focus_targets)
        for widget in fields.values():
            self._track_focus(widget, target, self._term_focus_targets)
        for key, widget in fields.items():
            if isinstance(widget, QComboBox):
                widget.currentIndexChanged.connect(
                    lambda _index, item=index, field=key, control=widget: (
                        self._update_term(item, field, control.currentData())
                    )
                )
            elif isinstance(widget, QDoubleSpinBox):
                widget.valueChanged.connect(
                    lambda value, item=index, field=key: self._update_term(
                        item, field, value
                    )
                )
        return card

    @staticmethod
    def _numeric_field(minimum: float, maximum: float, value: object) -> QDoubleSpinBox:
        field = QDoubleSpinBox()
        field.setRange(minimum, maximum)
        field.setDecimals(CONSTANT.UI.OBJECTIVE.FIELD_DECIMALS)
        field.setValue(float(value))
        field.setKeyboardTracking(False)
        return field

    @staticmethod
    def _set_combo_value(combo: QComboBox, value: object) -> None:
        index = combo.findData(value)
        combo.setCurrentIndex(max(index, 0))

    def _update_term_controls(self) -> None:
        if self._obj is None:
            return
        for index, fields in enumerate(self._term_fields):
            if index >= len(self._obj.objective_terms):
                break
            term = self._obj.objective_terms[index]
            for key, widget in fields.items():
                if widget.hasFocus():
                    continue
                if isinstance(widget, QComboBox):
                    with QSignalBlocker(widget):
                        self._set_combo_value(widget, term.get(key))
                elif isinstance(widget, WorkspaceObjectiveEditor):
                    widget.refresh_status()
                elif isinstance(widget, QDoubleSpinBox):
                    value = term.get(key)
                    if value is not None:
                        with QSignalBlocker(widget):
                            widget.setValue(float(value))

    def _update_term(self, index: int, key: str, value: object) -> None:
        if self._loading or self._obj is None:
            return
        if not 0 <= index < len(self._obj.objective_terms):
            return
        if key == "step_name":
            value = str(value) if value is not None else None
        elif key in {"target", "weight"}:
            value = float(value)
        elif key == "direction":
            value = str(value)
        else:
            value = str(value or "")
        term = self._obj.objective_terms[index]
        if term.get(key) == value:
            return
        term[key] = value
        if key == "direction":
            self._term_signature = None
            self._sync_terms()
        self.changed.emit(self._obj)

    def _save_jacobian(self) -> None:
        if self._loading or self._obj is None or self._problem is None:
            return
        self._problem.set_jacobian_components(self.jacobian_loads.selected_names())
        self.changed.emit(self._obj)

    def _add_term(self, term_type: str) -> None:
        if self._obj is None:
            return
        term = objective_term_config(term_type)
        self._obj.objective_terms.append(term)
        self._term_signature = None
        self._sync_terms()
        self.changed.emit(self._obj)

    def _delete_terms(self, terms: list[dict]) -> bool:
        remove_unused = confirm_case_cleanup(self, unused_cases(self._problem, terms))
        if remove_unused is None:
            return False
        remove_objectives(self._problem, terms, remove_unused)
        return True

    def _remove_term(self, index: int) -> None:
        if self._obj is None:
            return
        if not self._delete_terms([self._obj.objective_terms[index]]):
            return
        self._term_signature = None
        self._sync_terms()
        self.changed.emit(self._obj)

    def _move_term(self, index: int, delta: int) -> None:
        if self._obj is None:
            return
        terms = self._obj.objective_terms
        destination = index + delta
        if not 0 <= destination < len(terms):
            return
        terms[index], terms[destination] = terms[destination], terms[index]
        self._term_signature = None
        self._sync_terms()
        self.changed.emit(self._obj)
