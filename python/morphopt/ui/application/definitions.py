"""Use cases for creating, editing and serializing problem definitions."""

from __future__ import annotations

import json
from pathlib import Path

from ...utils.paths import sanitize_name
from ..codegen.assets import (
    PYTHON_ASSET_DIRECTORY,
    collect_python_assets,
    external_asset_fields,
)
from ..codegen.generator import generate_source
from ..i18n import LocalizedMessage, localized_message
from ..model.loaders import load_morph, save_morph
from ..model.problem import (
    GeometryNode,
    LoadsNode,
    MaterialsNode,
    ObjectiveNode,
    ProblemDefinition,
    ProblemNode,
    SolverNode,
    StepsNode,
    UpdaterNode,
)
from .edit_history import EditHistory, EditOperation, EditSnapshot


def _synchronize_problem(problem: ProblemDefinition) -> None:
    problem.resolve_references()
    problem.align_surface_dependent_state()
    from .load_cases import synchronize_workspaces

    synchronize_workspaces(problem)


class ProblemSession:
    """Single application-level owner of the definition being edited.

    The domain objects stay plain Python objects.  This session gathers the
    cross-object operations which previously lived in individual widgets, so
    every view follows the same synchronization and validation rules.
    """

    def __init__(self, problem: ProblemDefinition):
        """Initialize ProblemSession and its configuration state.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
        """
        self._problem = problem
        self.history = EditHistory()
        self.reset_history()

    @property
    def problem(self) -> ProblemDefinition:
        """Return problem.

        Returns:
            ProblemDefinition: Problem.
        """
        return self._problem

    def replace(self, problem: ProblemDefinition) -> None:
        """Return replace.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
        """
        self._problem = problem
        self.reset_history()

    def snapshot(
        self,
        description: str = "",
        selection: tuple[int, ...] | None = None,
        operation: EditOperation = "modified",
    ) -> EditSnapshot:
        """Return snapshot.

        Args:
            description (str): Human-readable explanation associated with the entry.
            selection (tuple[int, ...] | None): Selection identifying the active model or result
                item.
            operation (EditOperation): CAD history operation or application action being processed.

        Returns:
            EditSnapshot: Snapshot.
        """
        state = json.dumps(
            self._problem.to_dict(),
            ensure_ascii=False,
            separators=(",", ":"),
        ).encode("utf-8")
        return EditSnapshot(state, description, selection, operation=operation)

    def reset_history(self) -> None:
        """Reset history."""
        self.history.reset(self.snapshot())

    def record_edit(
        self,
        description: str,
        *,
        selection: tuple[int, ...] | None = None,
        merge_key: object | None = None,
        operation: EditOperation = "modified",
    ) -> bool:
        """Return record edit.

        Args:
            description (str): Human-readable explanation associated with the entry.
            selection (tuple[int, ...] | None): Selection identifying the active model or result
                item.
            merge_key (object | None): Key identifying edits that can be coalesced into one history
                operation.
            operation (EditOperation): CAD history operation or application action being processed.

        Returns:
            bool: Record edit.
        """
        return self.history.commit(
            self.snapshot(description, selection, operation), merge_key=merge_key
        )

    def restore_edit(self, offset: int) -> EditSnapshot:
        """Restore edit.

        Args:
            offset (int): Signed plane or surface offset in model length units.

        Returns:
            EditSnapshot: Restore edit.
        """
        return self.restore_edit_step(self.history.target(offset).step_id)

    def restore_edit_step(self, step_id: int) -> EditSnapshot:
        """Decode before moving the cursor, so invalid snapshots cannot lose history.

        Args:
            step_id (int): Stable edit-history node identifier, independent of the displayed row
                index.

        Returns:
            EditSnapshot: Decode before moving the cursor, so invalid snapshots cannot lose history.
        """
        snapshot = self.history.node(step_id).snapshot
        problem = ProblemDefinition.from_dict(json.loads(snapshot.state))
        problem.device = self._problem.device
        if problem.solver and self._problem.solver:
            problem.solver.process_devices = list(self._problem.solver.process_devices)
            problem.solver.num_process = len(problem.solver.process_devices)
        self._problem = problem
        self.history.select(step_id)
        return snapshot

    def synchronize(self) -> None:
        """Normalize derived links after loading or editing the model."""
        _synchronize_problem(self._problem)

    def source(self, *, synchronize: bool = True) -> str:
        """Return runnable source for the current, synchronized definition.

        Args:
            synchronize (bool): Synchronize derived definition state after applying the edit when
                True.

        Returns:
            str: Runnable source for the current, synchronized definition.
        """
        if synchronize:
            self.synchronize()
        return generate_source(self._problem)

    def validate_references(self) -> None:
        """Check required model references before the runnable script is generated."""
        problem = self._problem
        groups = [
            [node.name for node in nodes]
            for nodes in (
                problem.parts(),
                problem.material_nodes(),
                problem.fea_components(),
                [instance for part in problem.parts() for instance in part.instances],
            )
        ]
        groups.append(
            list(problem.steps.step_values) if problem.steps is not None else []
        )
        for names in groups:
            seen = set()
            for name in names:
                if name != sanitize_name(name):
                    raise ValueError(
                        localized_message("ui.validation.portable_name", name=name)
                    )
                if name.casefold() in seen:
                    raise ValueError(
                        localized_message("ui.validation.duplicate", name=name)
                    )
                seen.add(name.casefold())
        reference_fields = {
            "instance_name",
            "instance_name1",
            "instance_name2",
            "rp_name",
            "rp_name1",
            "rp_name2",
            "surface_name",
            "surface_name1",
            "surface_name2",
            "set_nodes_name",
            "element_name",
            "obj_name",
        }

        for component in self._problem.fea_components():
            for field in component.fields:
                key = field.key
                if key in reference_fields and not component.get_field(key):
                    raise ValueError(
                        localized_message(
                            "ui.errors.generator.component_value_must_select_value",
                            value_0=component.name,
                            value_1=key,
                        )
                    )
        for material in self._problem.material_nodes():
            if material.part is None:
                raise ValueError(
                    localized_message(
                        "ui.errors.generator.component_value_must_select_value",
                        value_0=material.name,
                        value_1="part_name",
                    )
                )

    def set_label(self, value: str) -> bool:
        """Set label.

        Args:
            value (str): Value assigned to or evaluated for the selected field.

        Returns:
            bool: Set label.
        """
        value = value.strip()
        if not value or value == self._problem.label:
            return False
        self._problem.label = value
        self._problem.root.name = value
        return True

    def set_result_folder(self, value: str) -> bool:
        """Set result folder.

        Args:
            value (str): Value assigned to or evaluated for the selected field.

        Returns:
            bool: Set result folder.
        """
        value = value.strip()
        if value == self._problem.result_folder:
            return False
        self._problem.result_folder = value
        return True

    def set_device(self, value: str) -> bool:
        """Set device.

        Args:
            value (str): Value assigned to or evaluated for the selected field.

        Returns:
            bool: Set device.
        """
        value = value.strip()
        if not value or value == self._problem.device:
            return False
        self._problem.device = value
        return True


class ProblemLibrary:
    """Problem creation, serialization and export gateway.

    Initial models are built by Quickstart. Dialog
    ownership remains in the Qt window; definition IO stays centralized here.
    """

    @staticmethod
    def create(method: str = "shapeopt", label: str | None = None) -> ProblemDefinition:
        """Create a Quickstart model; its method only selects initial components.

        Args:
            method (str): Quick-start model family selecting the available geometry and objective
                templates.
            label (str | None): Human-readable label associated with the definition or result.

        Returns:
            ProblemDefinition: Create a Quickstart model; its method only selects initial
                components.
        """
        from .quickstart import QuickstartOptions, build_quickstart

        options = QuickstartOptions.for_method(method)
        options.label = label or "Untitled"
        return build_quickstart(options)

    @staticmethod
    def create_blank(label: str = "Untitled") -> ProblemDefinition:
        """Create an empty editable definition with the standard tree sections.

        Args:
            label (str): Human-readable label associated with the definition or result.

        Returns:
            ProblemDefinition: Create an empty editable definition with the standard tree sections.
        """
        problem = ProblemDefinition(label=label)
        problem.root = ProblemNode(
            name=label,
            children=[
                GeometryNode(),
                LoadsNode(),
                StepsNode(params={"step_values": {"load_case_1": {}}}),
                MaterialsNode(),
                ObjectiveNode(),
                SolverNode(),
                UpdaterNode(),
            ],
        )
        return problem

    @staticmethod
    def load(
        path: str | Path,
        *,
        issues: list[LocalizedMessage] | None = None,
    ) -> ProblemDefinition:
        """Load the ProblemLibrary state.

        Args:
            path (str | Path): Filesystem path read, restored, or written by this operation.
            issues (list[LocalizedMessage] | None): Optional list receiving recoverable import or
                validation messages.

        Returns:
            ProblemDefinition: Load the ProblemLibrary state.
        """
        problem = load_morph(str(path), issues=issues)
        _synchronize_problem(problem)
        return problem

    @staticmethod
    def save(problem: ProblemDefinition, path: str | Path) -> str:
        """Save the ProblemLibrary state.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
            path (str | Path): Filesystem path read, restored, or written by this operation.

        Returns:
            str: Save the ProblemLibrary state.
        """
        _synchronize_problem(problem)
        return save_morph(problem, str(path))

    @staticmethod
    def export_python(
        problem: ProblemDefinition,
        path: str | Path,
    ) -> str:
        """Export python.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
            path (str | Path): Filesystem path read, restored, or written by this operation.

        Returns:
            str: Export python.
        """
        from copy import deepcopy

        from ..model.node_types.cad import StepImportOperationNode

        problem = deepcopy(problem)
        _synchronize_problem(problem)
        paths, files = collect_python_assets(problem)
        output = Path(path)
        asset_directory = output.parent / PYTHON_ASSET_DIRECTORY
        asset_directory.mkdir(parents=True, exist_ok=True)
        for asset in files.values():
            (asset_directory / asset.name).write_bytes(asset.content)
        for node, field in external_asset_fields(problem):
            node.set_field(field, paths[id(node)])
        if problem.objective and problem.objective.objective_function:
            for variable in problem.objective.objective_function.get(
                "variables", {}
            ).values():
                if id(variable) in paths:
                    variable.pop("source", None)
                    variable["file"] = paths[id(variable)]
        task = output.with_suffix(".morph")
        document = problem.to_dict()

        def externalize_step(node, data):
            if isinstance(node, StepImportOperationNode) and paths.get(id(node)):
                data["params"].pop("data", None)
                data["params"]["file"] = paths[id(node)]
            for child, raw in zip(node.children, data["children"], strict=True):
                externalize_step(child, raw)

        externalize_step(problem.root, document["root"])
        task.write_text(
            json.dumps(document, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )
        devices = problem.solver.process_devices if problem.solver else []
        source = (
            "from pathlib import Path\n\nimport morphopt\n\n\n"
            'if __name__ == "__main__":\n'
            '    task = Path(__file__).with_suffix(".morph")\n'
            f"    morphopt.run(task, device={problem.device!r}, solver_devices={devices!r})\n"
        )
        output.write_text(source, encoding="utf-8")
        return str(output)

    @staticmethod
    def export_python_bundle(problem: ProblemDefinition, folder: str | Path) -> str:
        """Export a runnable module and its assets into a named folder.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
            folder (str | Path): Directory containing the optimization run or archive.

        Returns:
            str: Export a runnable module and its assets into a named folder.
        """
        directory = Path(folder)
        output = directory / f"{directory.name}.py"
        return ProblemLibrary.export_python(problem, output)
