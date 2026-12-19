"""Concrete problem structure and model-section nodes."""

from __future__ import annotations

from collections.abc import Iterator, Sequence
from copy import deepcopy
from typing import TYPE_CHECKING, Any, ClassVar

from ....constants import CONSTANT
from ...i18n import localized_message
from ..base_nodes import (
    KIND_GEOMETRY,
    KIND_INSTANCE,
    KIND_LOADS,
    KIND_MATERIALS,
    KIND_OBJECTIVE,
    KIND_PROBLEM,
    KIND_SOLVER,
    KIND_STEPS,
    KIND_UPDATER,
    FEAComponentNode,
    MaterialNode,
    Node,
    PartNode,
    SurfaceNode,
)
from ..fields import FieldSpec

if TYPE_CHECKING:
    from ..problem import ProblemDefinition
    from .parts import BoundaryPartNode


class ProblemNode(Node):
    """Root of one problem-definition tree; holds the ordered sections."""

    kind = KIND_PROBLEM
    label_key: ClassVar[str] = "ui.widgets.model_tree.container.problem"
    backend_class: ClassVar[str] = "Controller"

    def __init__(
        self,
        kind: str | None = None,
        name: str = "",
        params: dict[str, Any] | None = None,
        children: Sequence[Node] | None = None,
    ) -> None:
        """Initialize ProblemNode and its configuration state.

        Args:
            kind (str | None): Registered category or provider identifier used to dispatch the
                operation.
            name (str): Name identifying the item in its owning collection.
            params (dict[str, Any] | None): Editable parameter fields of this definition node or
                interface configuration.
            children (Sequence[Node] | None): Child definition nodes in registration order.
        """
        self.geometry: GeometryNode | None = None
        self.loads: LoadsNode | None = None
        self.steps: StepsNode | None = None
        self.materials: MaterialsNode | None = None
        self.objective: ObjectiveNode | None = None
        self.solver: SolverNode | None = None
        self.updater: UpdaterNode | None = None
        super().__init__(kind=kind, name=name, params=params, children=children)

    @property
    def children(self) -> tuple[Node, ...]:
        """Return children.

        Returns:
            tuple[Node, ...]: Children.
        """
        return tuple(
            section
            for section in (
                self.geometry,
                self.loads,
                self.steps,
                self.materials,
                self.objective,
                self.solver,
                self.updater,
            )
            if section is not None
        )

    def add_child(self, node: Node, index: int | None = None) -> Node:
        """Add child.

        Args:
            node (Node): Definition node being inspected or edited.
            index (int | None): Zero-based position within the relevant collection.

        Returns:
            Node: Add child.
        """
        if isinstance(node, GeometryNode):
            if self.geometry is not None:
                raise ValueError(
                    localized_message(
                        "ui.errors.nodes.duplicate_section", section=node.kind
                    )
                )
            self.geometry = node
        elif isinstance(node, LoadsNode):
            if self.loads is not None:
                raise ValueError(
                    localized_message(
                        "ui.errors.nodes.duplicate_section", section=node.kind
                    )
                )
            self.loads = node
        elif isinstance(node, StepsNode):
            if self.steps is not None:
                raise ValueError(
                    localized_message(
                        "ui.errors.nodes.duplicate_section", section=node.kind
                    )
                )
            self.steps = node
        elif isinstance(node, MaterialsNode):
            if self.materials is not None:
                raise ValueError(
                    localized_message(
                        "ui.errors.nodes.duplicate_section", section=node.kind
                    )
                )
            self.materials = node
        elif isinstance(node, ObjectiveNode):
            if self.objective is not None:
                raise ValueError(
                    localized_message(
                        "ui.errors.nodes.duplicate_section", section=node.kind
                    )
                )
            self.objective = node
        elif isinstance(node, SolverNode):
            if self.solver is not None:
                raise ValueError(
                    localized_message(
                        "ui.errors.nodes.duplicate_section", section=node.kind
                    )
                )
            self.solver = node
        elif isinstance(node, UpdaterNode):
            if self.updater is not None:
                raise ValueError(
                    localized_message(
                        "ui.errors.nodes.duplicate_section", section=node.kind
                    )
                )
            self.updater = node
        else:
            return super().add_child(node, index)
        return node

    def remove_child(self, node: Node) -> None:
        """Remove child.

        Args:
            node (Node): Definition node being inspected or edited.
        """
        if node is self.geometry:
            self.geometry = None
        elif node is self.loads:
            self.loads = None
        elif node is self.steps:
            self.steps = None
        elif node is self.materials:
            self.materials = None
        elif node is self.objective:
            self.objective = None
        elif node is self.solver:
            self.solver = None
        elif node is self.updater:
            self.updater = None
        else:
            super().remove_child(node)

    def add_section(self, node: Node) -> Node:
        """Add section.

        Args:
            node (Node): Definition node being inspected or edited.

        Returns:
            Node: Add section.
        """
        return self.add_child(node)

    def section(self, kind: str) -> Node | None:
        """Return section.

        Args:
            kind (str): Registered category or provider identifier used to dispatch the operation.

        Returns:
            Node | None: Section.
        """
        return {
            "geometry": self.geometry,
            "loads": self.loads,
            "steps": self.steps,
            "materials": self.materials,
            "objective": self.objective,
            "solver": self.solver,
            "updater": self.updater,
        }[kind]

    def sections(self) -> list[Node]:
        """Return sections.

        Returns:
            list[Node]: Sections.
        """
        return list(self.children)


class GeometryNode(Node):
    """Initial-geometry section: an ordered set of Part definitions.

    Every :class:`PartNode` owns one Part plus its Instances;
    parameterised Parts additionally own their boundary surfaces as
    children (index 0 = outer boundary, 1.. = cavities).  The default
    Instance is ``<part>-1``; extra Instances are declared in the Part's
    ``define_instance`` method.

    Geometry-specific parameters belong to the child Parts. This node only
    owns and orders those Parts.
    """

    parts: list[PartNode]

    kind = KIND_GEOMETRY
    label_key: ClassVar[str] = "ui.widgets.model_tree.container.geometry"
    backend_class: ClassVar[str] = "GeometryParams"
    _FIELDS = ()

    @property
    def children(self) -> tuple[PartNode, ...]:
        """Return children.

        Returns:
            tuple[PartNode, ...]: Children.
        """
        return tuple(self.parts)

    def add_child(self, node: Node, index: int | None = None) -> Node:
        """Add child.

        Args:
            node (Node): Definition node being inspected or edited.
            index (int | None): Zero-based position within the relevant collection.

        Returns:
            Node: Add child.
        """
        if not isinstance(node, PartNode):
            return super().add_child(node, index)
        if index is None:
            self.parts.append(node)
        else:
            self.parts.insert(index, node)
        return node

    def remove_child(self, node: Node) -> None:
        """Remove child.

        Args:
            node (Node): Definition node being inspected or edited.
        """
        if not isinstance(node, PartNode):
            return super().remove_child(node)
        self.parts.remove(node)

    def __init__(
        self,
        kind: str | None = None,
        name: str = "Geometry",
        params: dict | None = None,
        children: Sequence[Node] | None = None,
    ) -> None:
        """Initialize GeometryNode and its configuration state.

        Args:
            kind (str | None): Registered category or provider identifier used to dispatch the
                operation.
            name (str): Name identifying the item in its owning collection.
            params (dict | None): Editable parameter fields of this definition node or interface
                configuration.
            children (Sequence[Node] | None): Child definition nodes in registration order.
        """
        self.parts: list[PartNode] = []
        super().__init__(kind=kind, name=name, children=children)

    # --------------------------------------------------------------- Parts
    def add_part(self, part: PartNode, index: int | None = None) -> PartNode:
        """Attach one Part definition and return it.

        Args:
            part (PartNode): Part whose geometry, mesh, or named sets are processed.
            index (int | None): Zero-based position within the relevant collection.

        Returns:
            PartNode: Attach one Part definition and return it.
        """
        self.add_child(part, index)
        return part

    def owner(self, surface: SurfaceNode) -> BoundaryPartNode | None:
        """Part holding ``surface`` (``None`` when it is detached).

        Args:
            surface (SurfaceNode): Surface interface to register, evaluate, or constrain.

        Returns:
            BoundaryPartNode | None: Part holding ``surface`` (``None`` when it is detached).
        """
        from .parts import BoundaryPartNode

        return next(
            (
                part
                for part in self.parts
                if isinstance(part, BoundaryPartNode) and surface in part.surfaces
            ),
            None,
        )

    # ------------------------------------------------------------- surfaces
    def surfaces(self) -> list[SurfaceNode]:
        """All boundary surfaces of every Part, in the canonical order.

        Returns:
            list[SurfaceNode]: All boundary surfaces of every Part, in the canonical order.
        """
        from .parts import BoundaryPartNode

        return [
            surface
            for part in self.parts
            if isinstance(part, BoundaryPartNode)
            for surface in part.surfaces
        ]

    def surface_count(self) -> int:
        """Return surface count.

        Returns:
            int: Surface count.
        """
        return len(self.surfaces())


class InstanceNode(Node):
    """One placement of a Part in the TorchFEA Assembly.

    ``translation`` and ``rotation`` are the three translational and three
    rotational exponential-coordinate components passed to TorchFEA as one
    ``[tx, ty, tz, rx, ry, rz]`` pose.
    """

    kind = KIND_INSTANCE
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "translation",
            "ui.schema.fields.translation.label.translation",
            "vec3",
            (0.0, 0.0, 0.0),
            doc_key="ui.schema.fields.translation.help.translation_tx_ty_tz_of_this_instance",
            components=("ui.parameters.tx", "ui.parameters.ty", "ui.parameters.tz"),
        ),
        FieldSpec(
            "rotation",
            "ui.schema.fields.rotation.label.rotation_exponential_coordinates",
            "vec3",
            (0.0, 0.0, 0.0),
            doc_key="ui.schema.fields.rotation.help.rotation_exponential_coordinates_rx_ry_rz",
            components=("ui.parameters.rx", "ui.parameters.ry", "ui.parameters.rz"),
        ),
    )

    def __init__(
        self,
        kind: str | None = None,
        name: str = "",
        params: dict | None = None,
        children: Sequence[Node] | None = None,
    ) -> None:
        """Initialize InstanceNode and its configuration state.

        Args:
            kind (str | None): Registered category or provider identifier used to dispatch the
                operation.
            name (str): Name identifying the item in its owning collection.
            params (dict | None): Editable parameter fields of this definition node or interface
                configuration.
            children (Sequence[Node] | None): Child definition nodes in registration order.
        """
        super().__init__(kind=kind, name=name, children=children)
        data = dict(params or {})
        self.translation = self._vector3(data.get("translation"), "translation")
        self.rotation = self._vector3(data.get("rotation"), "rotation")

    @staticmethod
    def _vector3(value: object, label: str) -> list[float] | str:
        if isinstance(value, str):
            return value
        values = [0.0, 0.0, 0.0] if value is None else [float(item) for item in value]
        if len(values) != 3:
            raise ValueError(
                localized_message(
                    "ui.errors.nodes.instance_value_must_have_exactly_3_components",
                    value_0=label,
                )
            )
        return values

    @property
    def pose(self) -> list[float]:
        """Return TorchFEA's six-component translation/rotation pose.

        Returns:
            list[float]: TorchFEA's six-component translation/rotation pose.
        """
        if isinstance(self.translation, str) or isinstance(self.rotation, str):
            raise ValueError(
                localized_message(
                    "ui.errors.nodes.a_helper_variable_pose_cannot_be_previewed_before_execution"
                )
            )
        return [*self.translation, *self.rotation]


class LoadsNode(Node):
    """Holds FEA components (loads, constraints, reference points, contacts)."""

    components: list[FEAComponentNode]

    kind = KIND_LOADS
    label_key: ClassVar[str] = "ui.widgets.model_tree.container.loads"
    backend_class: ClassVar[str] = ""

    @property
    def children(self) -> tuple[FEAComponentNode, ...]:
        """Return children.

        Returns:
            tuple[FEAComponentNode, ...]: Children.
        """
        return tuple(self.components)

    def add_child(self, node: Node, index: int | None = None) -> Node:
        """Add child.

        Args:
            node (Node): Definition node being inspected or edited.
            index (int | None): Zero-based position within the relevant collection.

        Returns:
            Node: Add child.
        """
        if not isinstance(node, FEAComponentNode):
            return super().add_child(node, index)
        if index is None:
            self.components.append(node)
        else:
            self.components.insert(index, node)
        return node

    def remove_child(self, node: Node) -> None:
        """Remove child.

        Args:
            node (Node): Definition node being inspected or edited.
        """
        if not isinstance(node, FEAComponentNode):
            return super().remove_child(node)
        self.components.remove(node)

    def __init__(
        self,
        kind: str | None = None,
        name: str = "",
        params: dict[str, Any] | None = None,
        children: Sequence[Node] | None = None,
    ) -> None:
        """Initialize LoadsNode and its configuration state.

        Args:
            kind (str | None): Registered category or provider identifier used to dispatch the
                operation.
            name (str): Name identifying the item in its owning collection.
            params (dict[str, Any] | None): Editable parameter fields of this definition node or
                interface configuration.
            children (Sequence[Node] | None): Child definition nodes in registration order.
        """
        self.components: list[FEAComponentNode] = []
        super().__init__(kind=kind, name=name, params=params, children=children)

    def add_component(
        self, component: FEAComponentNode, index: int | None = None
    ) -> FEAComponentNode:
        """Attach an FEA component and return it.

        Args:
            component (FEAComponentNode): Model, result, or interface component processed by the
                operation.
            index (int | None): Zero-based position within the relevant collection.

        Returns:
            FEAComponentNode: Attach an FEA component and return it.
        """
        self.add_child(component, index)
        return component


class StepsNode(Node):
    """Named cases in registration order, with load-object keyed amplitudes."""

    kind = KIND_STEPS
    label_key: ClassVar[str] = "ui.widgets.model_tree.container.steps"
    backend_class: ClassVar[str] = ""
    _FIELDS = ("step_values", "generated_by")

    def __init__(
        self,
        kind: str | None = None,
        name: str = "Load steps",
        params: dict | None = None,
        children: Sequence[Node] | None = None,
    ) -> None:
        """Initialize StepsNode and its configuration state.

        Args:
            kind (str | None): Registered category or provider identifier used to dispatch the
                operation.
            name (str): Name identifying the item in its owning collection.
            params (dict | None): Editable parameter fields of this definition node or interface
                configuration.
            children (Sequence[Node] | None): Child definition nodes in registration order.
        """
        super().__init__(kind=kind, name=name, children=children)
        data = dict(params or {})
        self.generated_by: dict[str, str] = dict(data.get("generated_by", {}))
        self.step_values: dict[str, dict[FEAComponentNode | str, list]] = {
            name: dict(values)
            for name, values in data.get("step_values", {"load_case_1": {}}).items()
        }

    @property
    def num_steps(self) -> int:
        """Return num steps.

        Returns:
            int: Num steps.
        """
        return len(self.step_values)

    def field_items(self) -> Iterator[tuple[str, object]]:
        """Return field items.

        Returns:
            Iterator[tuple[str, object]]: Field items.
        """
        yield "generated_by", dict(self.generated_by)
        yield (
            "step_values",
            {
                name: {
                    key.name if isinstance(key, FEAComponentNode) else str(key): value
                    for key, value in values.items()
                }
                for name, values in self.step_values.items()
            },
        )


class LoadCaseNode(Node):
    """Editable interface to a case owned by StepsNode.

    Tree and editor views share the case dictionary, including across renames;
    no second set of amplitudes is stored on the interface.
    """

    kind = "load_case"
    backend_class = "LoadCase"

    def __init__(self, problem: ProblemDefinition, name: str) -> None:
        """Initialize LoadCaseNode and its configuration state.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
            name (str): Name identifying the item in its owning collection.
        """
        self.problem = problem
        self.steps = problem.steps
        self.values = self.steps.step_values[name]
        super().__init__(name=name)

    @property
    def name(self) -> str:
        """Return the registered component name.

        Returns:
            str: The registered component name.
        """
        return next(
            (
                name
                for name, values in self.steps.step_values.items()
                if values is self.values
            ),
            self._name,
        )

    @name.setter
    def name(self, value: str) -> None:
        """Set the registered component name.

        Args:
            value (str): New registered component name.
        """
        self._name = value

    def __hash__(self) -> int:
        return hash((id(self.steps), id(self.values)))

    def __eq__(self, other: object) -> bool:
        return (
            isinstance(other, LoadCaseNode)
            and self.steps is other.steps
            and self.values is other.values
        )

    def parameters(self) -> dict[str, tuple[FEAComponentNode, FieldSpec]]:
        """Return parameters.

        Returns:
            dict[str, tuple[FEAComponentNode, FieldSpec]]: Parameters.
        """
        return {
            f"{load.name}.{field.key}": (load, field)
            for load in self.problem.amplitude_components()
            for field in load.value_fields
        }

    def get_field(self, key: str, default: object = None) -> object:
        """Get field.

        Args:
            key (str): Lookup key identifying the requested field or registered item.
            default (object): Value used when no explicit value is supplied.

        Returns:
            object: Field.
        """
        parameter = self.parameters().get(key)
        if parameter is None:
            return super().get_field(key, default)
        load, field = parameter
        index = load.value_fields.index(field)
        values = self.values.get(load, [])
        return values[index] if index < len(values) else field.new_default()

    def set_field(self, key: str, value: object) -> None:
        """Set field.

        Args:
            key (str): Lookup key identifying the requested field or registered item.
            value (object): Value assigned to or evaluated for the selected field.
        """
        load, field = self.parameters()[key]
        values = [
            self.get_field(f"{load.name}.{entry.key}") for entry in load.value_fields
        ]
        values[load.value_fields.index(field)] = value
        self.values[load] = values


class MaterialsNode(Node):
    """Container for the ordered material definitions."""

    assignments: list[MaterialNode]

    kind = KIND_MATERIALS
    label_key: ClassVar[str] = "ui.widgets.model_tree.container.materials"
    backend_class: ClassVar[str] = "MaterialsParams"

    @property
    def children(self) -> tuple[MaterialNode, ...]:
        """Return children.

        Returns:
            tuple[MaterialNode, ...]: Children.
        """
        return tuple(self.assignments)

    def add_child(self, node: Node, index: int | None = None) -> Node:
        """Add child.

        Args:
            node (Node): Definition node being inspected or edited.
            index (int | None): Zero-based position within the relevant collection.

        Returns:
            Node: Add child.
        """
        if not isinstance(node, MaterialNode):
            return super().add_child(node, index)
        if index is None:
            self.assignments.append(node)
        else:
            self.assignments.insert(index, node)
        return node

    def remove_child(self, node: Node) -> None:
        """Remove child.

        Args:
            node (Node): Definition node being inspected or edited.
        """
        if not isinstance(node, MaterialNode):
            return super().remove_child(node)
        self.assignments.remove(node)

    def __init__(
        self,
        kind: str | None = None,
        name: str = "",
        params: dict[str, Any] | None = None,
        children: Sequence[Node] | None = None,
    ) -> None:
        """Initialize MaterialsNode and its configuration state.

        Args:
            kind (str | None): Registered category or provider identifier used to dispatch the
                operation.
            name (str): Name identifying the item in its owning collection.
            params (dict[str, Any] | None): Editable parameter fields of this definition node or
                interface configuration.
            children (Sequence[Node] | None): Child definition nodes in registration order.
        """
        self.assignments: list[MaterialNode] = []
        super().__init__(kind=kind, name=name, params=params, children=children)

    def add_material(
        self, material: MaterialNode, index: int | None = None
    ) -> MaterialNode:
        """Add material.

        Args:
            material (MaterialNode): Material interface whose assignments or design variables are
                processed.
            index (int | None): Zero-based position within the relevant collection.

        Returns:
            MaterialNode: Add material.
        """
        self.add_child(material, index=index)
        return material


class ObjectiveNode(Node):
    """Ordered objective and metric terms plus requested load Jacobians."""

    kind = KIND_OBJECTIVE
    label_key: ClassVar[str] = "ui.widgets.model_tree.container.objective"
    backend_class: ClassVar[str] = "ObjectiveFunction"
    _FIELDS = (
        "objective_function",
        "objective_terms",
        "metrics_terms",
        "jacobian_needed",
    )

    def __init__(
        self,
        kind: str | None = None,
        name: str = "Objective Function",
        params: dict | None = None,
        children: Sequence[Node] | None = None,
    ) -> None:
        """Initialize ObjectiveNode and its configuration state.

        Args:
            kind (str | None): Registered category or provider identifier used to dispatch the
                operation.
            name (str): Name identifying the item in its owning collection.
            params (dict | None): Editable parameter fields of this definition node or interface
                configuration.
            children (Sequence[Node] | None): Child definition nodes in registration order.
        """
        super().__init__(kind=kind, name=name, children=children)
        data = dict(params or {})
        self.objective_function: dict | None = deepcopy(data.get("objective_function"))
        self.objective_terms: list[dict[str, Any]] = [
            dict(item) for item in data.get("objective_terms", ())
        ]
        self.metrics_terms: list[dict[str, Any]] = [
            dict(item) for item in data.get("metrics_terms", ())
        ]
        self.jacobian_needed: list[FEAComponentNode | str] = list(
            data.get("jacobian_needed") or []
        )

    def field_items(self) -> Iterator[tuple[str, object]]:
        """Serialize objective, metric, and Jacobian selections.

        Returns:
            Iterator[tuple[str, object]]: Serialize objective, metric, and Jacobian selections.
        """
        if self.objective_function is not None:
            yield "objective_function", self.objective_function
            return
        yield "objective_terms", self.objective_terms
        yield "metrics_terms", self.metrics_terms
        yield (
            "jacobian_needed",
            [
                item.name if isinstance(item, FEAComponentNode) else str(item)
                for item in self.jacobian_needed
            ],
        )


class SolverNode(Node):
    """FEA solver settings (process count, per-process devices, task partitioning).

    Canonical parameters are explicit, typed attributes assigned in
    ``__init__``.
    """

    kind = KIND_SOLVER
    label_key: ClassVar[str] = "ui.widgets.model_tree.container.solver"
    backend_class: ClassVar[str] = "Solver"
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "num_process",
            "ui.schema.fields.num_process.label.processes",
            "int",
            CONSTANT.KERNEL.SOLVER.NUM_PROCESS,
            doc_key="ui.schema.fields.num_process.help.number_of_fea_solver_processes",
            minimum=1,
        ),
        FieldSpec(
            "process_devices",
            "ui.schema.fields.process_devices.label.process_devices",
            "vecN",
            ("cpu",),
            doc_key="ui.schema.fields.process_devices.help.one_device_per_process",
        ),
        FieldSpec(
            "task_step_list",
            "ui.schema.fields.task_step_list.label.task_step_list",
            "vecN",
            (),
            doc_key="ui.schema.fields.task_step_list.help.partition_of_load_steps_over_processes_empty_auto",
        ),
    )

    def __init__(
        self,
        kind: str | None = None,
        name: str = "Solver",
        params: dict | None = None,
        children: Sequence[Node] | None = None,
    ) -> None:
        """Initialize SolverNode and its configuration state.

        Args:
            kind (str | None): Registered category or provider identifier used to dispatch the
                operation.
            name (str): Name identifying the item in its owning collection.
            params (dict | None): Editable parameter fields of this definition node or interface
                configuration.
            children (Sequence[Node] | None): Child definition nodes in registration order.
        """
        super().__init__(kind=kind, name=name, children=children)
        data = dict(params or {})
        # ---- explicit typed parameters ----------------------------------
        self.num_process: int | str = data.get(
            "num_process", CONSTANT.KERNEL.SOLVER.NUM_PROCESS
        )
        process_count = self.num_process if isinstance(self.num_process, int) else None
        devices = data.get("process_devices")
        if devices is None:
            # Older definitions stored the available GPU list; expand that
            # selection into the same round-robin assignment for each process.
            gpus = list(data.get("gpus") or [])
            if gpus and process_count is None:
                devices = gpus
            elif gpus:
                devices = [gpus[index % len(gpus)] for index in range(process_count)]
            else:
                devices = ["cpu"] * (process_count or 1)
        self.process_devices: list[str] = list(devices)
        if process_count is not None:
            self.resize_process_devices(process_count)
        self.task_step_list: list = list(data.get("task_step_list") or [])

    def field_items(self) -> Iterator[tuple[str, object]]:
        """Persist only the task grouping. Devices belong to the current launch."""
        yield "task_step_list", self.task_step_list

    def resize_process_devices(self, count: int) -> None:
        """Keep one device entry per process, defaulting added entries to CPU.

        Args:
            count (int): Number of repeated objects or records requested.
        """
        count = max(0, count)
        self.process_devices = (self.process_devices + ["cpu"] * count)[:count]


class UpdaterNode(Node):
    """Optimisation sub-updater configuration (geometry / materials section).

    Each section is a list of config dicts, one for every updated target.
    Geometry configs keep an ordered ``symmetry_constraints`` list and a
    separate penalty ``constraints`` list; materials currently keep penalty
    ``constraints``.
    """

    kind = KIND_UPDATER
    label_key: ClassVar[str] = "ui.widgets.model_tree.container.updater"
    backend_class: ClassVar[str] = "Updaters"
    _FIELDS = ("geometry", "materials")

    def __init__(
        self,
        kind: str | None = None,
        name: str = "Updater",
        params: dict | None = None,
        children: Sequence[Node] | None = None,
    ) -> None:
        """Initialize UpdaterNode and its configuration state.

        Args:
            kind (str | None): Registered category or provider identifier used to dispatch the
                operation.
            name (str): Name identifying the item in its owning collection.
            params (dict | None): Editable parameter fields of this definition node or interface
                configuration.
            children (Sequence[Node] | None): Child definition nodes in registration order.
        """
        super().__init__(kind=kind, name=name, children=children)
        data = dict(params or {})
        self.geometry: list[dict] = list(data.get("geometry") or [])
        self.materials: list[dict] = list(data.get("materials") or [])
        if any("code" in config for config in self.geometry + self.materials):
            raise ValueError(
                localized_message(
                    "ui.errors.nodes.raw_updater_code_is_unsupported_use_method_overrides"
                )
            )

    def field_items(self) -> Iterator[tuple[str, object]]:
        """Serialize object targets without retaining name references in memory.

        Returns:
            Iterator[tuple[str, object]]: Serialize object targets without retaining name references
                in memory.
        """
        yield (
            "geometry",
            [self._serialize_config(config, "part_name") for config in self.geometry],
        )
        yield (
            "materials",
            [
                self._serialize_config(config, "material_name")
                for config in self.materials
            ],
        )

    @staticmethod
    def _serialize_config(config: dict, name_key: str) -> dict:
        target = config.get("target")
        data = {key: value for key, value in config.items() if key != "target"}
        if isinstance(target, Node):
            data[name_key] = target.name
        elif name_key not in data:
            data[name_key] = ""
        return data

    def add_geometry_config(self, config: dict | None = None) -> dict:
        """Append one geometry sub-updater config and return it.

        Args:
            config (dict | None): Configuration dictionary for the selected model or updater
                interface.

        Returns:
            dict: Append one geometry sub-updater config and return it.
        """
        from ..configuration import geometry_updater_config

        config = config if config is not None else geometry_updater_config()
        self.geometry.append(config)
        return config

    def add_materials_config(self, config: dict | None = None) -> dict:
        """Append one material sub-updater config and return it.

        Args:
            config (dict | None): Configuration dictionary for the selected model or updater
                interface.

        Returns:
            dict: Append one material sub-updater config and return it.
        """
        from ..configuration import materials_updater_config

        config = config if config is not None else materials_updater_config()
        self.materials.append(config)
        return config
