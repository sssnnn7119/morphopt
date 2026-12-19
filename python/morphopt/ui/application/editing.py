"""Definition construction and editing policies shared by all UI entry points."""

from __future__ import annotations

from ..model.node_types.parts import BoundaryPartNode, CADPartNode, INPPartNode
from ..model.problem import (
    CADOperationNode,
    FEAComponentNode,
    LoadCaseNode,
    MaterialNode,
    Node,
    PartNode,
    ProblemDefinition,
    SolverNode,
    StepsNode,
    SurfaceNode,
)
from ..model.registry import (
    LOAD_TYPES,
)
from .part_sets import PartSetCatalog
from .updaters import symmetry_item, updater_item


class DefinitionCommands:
    """Construct nodes with registered defaults; domain objects own links.

    This service contains no dialogs or selection/rendering behavior. It can be
    used from a script as well as from the Qt action controller.
    """

    def __init__(self, problem: ProblemDefinition):
        """Initialize DefinitionCommands and its configuration state.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
        """
        self.problem = problem

    def add_part(self, part_type: str) -> PartNode:
        """Add part.

        Args:
            part_type (str): Registered Part implementation type.

        Returns:
            PartNode: Add part.
        """
        name = self.problem.suggest_part_name()
        node = PartNode.create(part_type, name=name)
        self.problem.add_part(node)
        return node

    def add_surface(
        self,
        surface_type: str,
        owner: BoundaryPartNode,
    ) -> SurfaceNode:
        """Add surface.

        Args:
            surface_type (str): Registered boundary-surface implementation type.
            owner (BoundaryPartNode): Owning definition node or collection.

        Returns:
            SurfaceNode: Add surface.
        """
        node = SurfaceNode.create(surface_type)
        self.problem.add_surface(node, part=owner)
        return node

    def add_component(self, component_type: str) -> FEAComponentNode:
        """Add component.

        Args:
            component_type (str): Registered load or boundary-condition interface type.

        Returns:
            FEAComponentNode: Add component.
        """
        reference_fields = {
            "instance_name",
            "instance_name1",
            "instance_name2",
            "surface_name",
            "surface_name1",
            "surface_name2",
            "set_nodes_name",
        }
        node = FEAComponentNode.create(
            component_type,
            **{
                field.key: ""
                for field in LOAD_TYPES[component_type].fields
                if field.key in reference_fields
            },
        )
        node.name = self.problem.suggest_component_name(node.name_hint)
        self.problem.add_component(node)
        return node

    def add_material(self, material_type: str) -> MaterialNode:
        """Add material.

        Args:
            material_type (str): Registered material-interface implementation type.

        Returns:
            MaterialNode: Add material.
        """
        node = MaterialNode.create(material_type)
        names = {material.name for material in self.problem.material_nodes()}
        index = 1
        while f"material_{index}" in names:
            index += 1
        node.name = f"material_{index}"
        self.problem.add_material(node)
        parts = self.problem.parts()
        if len(parts) == 1:
            set_node_field(node, "part_name", parts[0], self.problem)
        return node

    def next_operation_id(self, owner: CADPartNode, operation_type: str) -> str:
        """Return next operation id.

        Args:
            owner (CADPartNode): Owning definition node or collection.
            operation_type (str): Registered CAD feature type used to create the operation.

        Returns:
            str: Next operation id.
        """
        used = {item.operation_id for item in owner.operations}
        index = 1
        while f"{operation_type}-{index}" in used:
            index += 1
        return f"{operation_type}-{index}"

    def add_cad_operation(
        self,
        owner: CADPartNode,
        operation_type: str,
        operation_id: str,
        **values,
    ) -> CADOperationNode:
        """Add cad operation.

        Args:
            owner (CADPartNode): Owning definition node or collection.
            operation_type (str): Registered CAD feature type used to create the operation.
            operation_id (str): Stable identifier of the CAD history operation.
            **values: Additional keyword arguments accepted by the shared interface.

        Returns:
            CADOperationNode: Add cad operation.
        """
        node = CADOperationNode.create(operation_type, operation_id, **values)
        self.problem.add_cad_operation(owner, node)
        return node

    def available_optimizer_targets(self) -> list[PartNode | MaterialNode]:
        """Actual components that can receive a new updater, in model order.

        Returns:
            list[PartNode | MaterialNode]: Actual components that can receive a new updater, in
                model order.
        """
        if self.problem.updater is None:
            return []
        candidates = [
            node
            for node in self.problem.parts() + self.problem.material_nodes()
            if node.is_updatable
        ]
        taken = {
            *(
                self.problem.config_part_node(config)
                for config in self.problem.updater.geometry
            ),
            *(
                self.problem.config_material_node(config)
                for config in self.problem.updater.materials
            ),
        }
        return [node for node in candidates if node not in taken]

    @staticmethod
    def add_updater_item(config: dict, item_type: str, category: str) -> None:
        """Add updater item.

        Args:
            config (dict): Configuration dictionary for the selected model or updater interface.
            item_type (str): Registered interface type used to create a new collection item.
            category (str): Interface or asset category used to select compatible editors or
                renderers.
        """
        key = "objective_functions" if category == "objectives" else "constraints"
        config.setdefault(key, []).append(updater_item(item_type, category))

    def add_symmetry_constraint(self, config: dict, item_type: str) -> bool:
        """Add symmetry constraint.

        Args:
            config (dict): Configuration dictionary for the selected model or updater interface.
            item_type (str): Registered interface type used to create a new collection item.

        Returns:
            bool: Add symmetry constraint.
        """
        target = self.problem.config_part_node(config)
        surfaces = target.surfaces if target is not None else []
        item = symmetry_item(item_type, surfaces)
        if item is None:
            return False
        config.setdefault("symmetry_constraints", []).append(item)
        return True


def set_node_field(
    node: Node, key: str, value, problem: ProblemDefinition | None = None
) -> bool:
    """Apply fields through aggregate reference/rename rules, never through widgets.

    Args:
        node (Node): Definition node being inspected or edited.
        key (str): Lookup key identifying the requested field or registered item.
        value: Value assigned to or evaluated for the selected field.
        problem (ProblemDefinition | None): Editable problem definition shared by the UI
            application services.

    Returns:
        bool: Apply fields through aggregate reference/rename rules, never through widgets.
    """
    from ..model.problem import INSTANCE_REFERENCE_FIELDS, REFERENCE_POINT_FIELDS

    if problem is not None:
        if isinstance(node, LoadCaseNode):
            load, field = node.parameters()[key]
            return LoadCaseSession(node.steps, problem).set_parameter(
                node.name, load, field.key, value
            )
        if (
            isinstance(node, FEAComponentNode)
            and node.type == "PenaltyDoF"
            and key in {"node_index", "direction"}
        ):
            try:
                node.set_field(key, value)
            except ValueError:
                return False
            return True
        if (
            isinstance(node, FEAComponentNode)
            and node.type == "PenaltyDoF"
            and key in {"obj_type", "obj_name"}
        ):
            from .fields import penalty_targets

            previous = node.obj_name
            node.set_field(key, value)
            if node.obj_name not in penalty_targets(problem, node):
                node.obj_name = ""
            if node.obj_name != previous:
                node.s = 0
            return True
        if isinstance(node, FEAComponentNode) and key in {
            *INSTANCE_REFERENCE_FIELDS,
            *REFERENCE_POINT_FIELDS,
        }:
            return problem.set_component_reference(node, key, value)
        if key == "part_name" and isinstance(node, MaterialNode):
            previous_part = node.part
            if not problem.set_material_part(node, value):
                return False
            if node.is_updatable and node.part is not previous_part:
                from ..visualization.geometry import PreviewGeometry
                from ..visualization.scene import MessageItem

                scene = PreviewGeometry().build(problem, "part", node.part)
                bounds = (
                    None
                    if any(isinstance(item, MessageItem) for item in scene.items)
                    else scene.bounds
                )
                node.bounding_box = list(bounds) if bounds is not None else [0.0] * 6
            return True
    node.set_field(key, value)
    if isinstance(node, INPPartNode) and key in {"mesh_file", "inp_part_name"}:
        parts = PartSetCatalog.inp_parts(node.mesh_file)
        if node.inp_part_name not in parts:
            node.inp_part_name = next(iter(parts)) if len(parts) == 1 else ""
        if node.exterior_surface not in PartSetCatalog.inp(node).surfaces:
            node.exterior_surface = ""
    return True


def rename_node(
    node: Node, name: str, problem: ProblemDefinition | None = None
) -> bool:
    """Return rename node.

    Args:
        node (Node): Definition node being inspected or edited.
        name (str): Name identifying the item in its owning collection.
        problem (ProblemDefinition | None): Editable problem definition shared by the UI
            application services.

    Returns:
        bool: Rename node.
    """
    name = name.strip()
    if not name or name == node.name:
        return False
    if problem is not None:
        if isinstance(node, LoadCaseNode):
            try:
                LoadCaseSession(node.steps, problem).rename(node.name, name)
            except ValueError:
                return False
            return True
        if node.kind == "instance":
            return problem.rename_instance(node, name)
        return problem.rename_definition(node, name)
    node.name = name
    return True


class LoadCaseSession:
    """Named case operations and amplitude editing, independent of widgets."""

    def __init__(self, steps: StepsNode, problem: ProblemDefinition) -> None:
        """Initialize LoadCaseSession and its configuration state.

        Args:
            steps (StepsNode): Named load-case definitions in registration order.
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
        """
        self.steps, self.problem = steps, problem

    def add(self) -> str:
        """Add the LoadCaseSession state.

        Returns:
            str: Add the LoadCaseSession state.
        """
        index = 1
        while f"load_case_{index}" in self.steps.step_values:
            index += 1
        name = f"load_case_{index}"
        self.steps.step_values[name] = {}
        return name

    def rename(self, name: str, new_name: str) -> None:
        """Return rename.

        Args:
            name (str): Name identifying the item in its owning collection.
            new_name (str): Replacement name for the selected registered item.
        """
        from .load_cases import rename_case

        rename_case(self.problem, name, new_name)

    def move(self, name: str, delta: int) -> bool:
        """Move the LoadCaseSession state.

        Args:
            name (str): Name identifying the item in its owning collection.
            delta (int): Signed collection displacement; -1 moves up and +1 moves down.

        Returns:
            bool: Move the LoadCaseSession state.
        """
        names = list(self.steps.step_values)
        index = names.index(name)
        target = index + delta
        if not 0 <= target < len(names):
            return False
        names[index], names[target] = names[target], names[index]
        self.steps.step_values = {key: self.steps.step_values[key] for key in names}
        return True

    def remove(
        self, name: str, *, remove_objectives: bool, remove_unused: bool
    ) -> None:
        """Remove the LoadCaseSession state.

        Args:
            name (str): Name identifying the item in its owning collection.
            remove_objectives (bool): Delete objectives referencing the removed load case when True;
                otherwise clear their case selection.
            remove_unused (bool): Remove generated load cases that have no remaining references when
                True.
        """
        from .load_cases import remove_case

        remove_case(self.problem, name, remove_objectives, remove_unused)

    def value(self, name: str, component: FEAComponentNode, key: str) -> float | str:
        """Return value.

        Args:
            name (str): Name identifying the item in its owning collection.
            component (FEAComponentNode): Model, result, or interface component processed by the
                operation.
            key (str): Lookup key identifying the requested field or registered item.

        Returns:
            float | str: Value.
        """
        index = next(
            i for i, field in enumerate(component.value_fields) if field.key == key
        )
        values = self.steps.step_values[name].get(component, [])
        return (
            values[index]
            if index < len(values)
            else component.value_fields[index].new_default()
        )

    def set_parameter(
        self,
        name: str,
        component: FEAComponentNode,
        key: str,
        value: float | str,
    ) -> bool:
        """Change one named scalar without rewriting the load's other values.

        Args:
            name (str): Name identifying the item in its owning collection.
            component (FEAComponentNode): Model, result, or interface component processed by the
                operation.
            key (str): Lookup key identifying the requested field or registered item.
            value (float | str): Value assigned to or evaluated for the selected field.

        Returns:
            bool: Change one named scalar without rewriting the load's other values.
        """
        if name not in self.steps.step_values:
            return False
        if isinstance(value, str):
            return False
        fields = component.value_fields
        values = [self.value(name, component, field.key) for field in fields]
        index = next(i for i, field in enumerate(fields) if field.key == key)
        values[index] = value
        self.steps.step_values[name][component] = values
        return True


class SolverTasks:
    """Read and write ordered load-case sequences for each process group."""

    def __init__(self, solver: SolverNode, problem: ProblemDefinition):
        """Initialize SolverTasks and its configuration state.

        Args:
            solver (SolverNode): Solver configuration whose devices and ordered task groups are
                edited.
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
        """
        self.solver, self.problem = solver, problem

    def groups(self) -> list[list[str]]:
        """Return each group's ordered cases; an empty definition means one per case.

        Returns:
            list[list[str]]: Each group's ordered cases; an empty definition means one per case.
        """
        names = (
            list(self.problem.steps.step_values)
            if self.problem.steps is not None
            else []
        )
        registered = set(names)
        included: set[str] = set()
        groups: list[list[str]] = []
        for steps in self.solver.task_step_list:
            group = []
            for name in steps:
                if name in registered and name not in included:
                    group.append(name)
                    included.add(name)
            if group:
                groups.append(group)
        if not self.solver.task_step_list:
            return [[name] for name in names]
        for name in names:
            if name not in included:
                groups.append([name])
        return groups

    def assign_groups(self, groups: list[list[str]]) -> None:
        """Store groups in display order and cases in their solve order.

        Args:
            groups (list[list[str]]): Ordered load-case groups processed as independent solver
                tasks.
        """
        names = (
            list(self.problem.steps.step_values)
            if self.problem.steps is not None
            else []
        )
        registered = set(names)
        included: set[str] = set()
        ordered: list[list[str]] = []
        for source in groups:
            group = []
            for name in source:
                if name in registered and name not in included:
                    group.append(name)
                    included.add(name)
            if group:
                ordered.append(group)
        ordered.extend([[name] for name in names if name not in included])
        self.solver.task_step_list = ordered
