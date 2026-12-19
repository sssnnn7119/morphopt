"""Static definition diagnostics, independent of widgets and geometry evaluation."""

from __future__ import annotations

import ast
import math
from collections import Counter
from numbers import Real
from pathlib import Path

from ...constants import CONSTANT
from ...utils.paths import sanitize_name
from ..i18n import tr
from ..model.fields import FieldSpec
from ..model.node_types.cad import StepImportOperationNode
from ..model.node_types.parts import BoundaryPartNode, CADPartNode
from ..model.problem import (
    INSTANCE_REFERENCE_FIELDS,
    REFERENCE_POINT_FIELDS,
    FEAComponentNode,
    MaterialNode,
    Node,
    ProblemDefinition,
)
from ..model.registry import (
    SURFACE_SYMMETRY_CONSTRAINTS,
    UPDATER_CATALOG,
    surface_factory_for_type,
)
from ..model.strategies import strategy_config, strategy_specs
from .expressions import expression_names
from .fields import fields_for_node, joint_parameter_issue
from .load_cases import workspace_spec
from .part_sets import PartSetCatalog


class DefinitionValidation:
    """Collect errors by definition identity without executing user definitions.

    Dictionary entries (objective terms and updater configurations) retain their
    own identities so navigation projections can display the same diagnostics.
    """

    def __init__(
        self, problem: ProblemDefinition, sets: PartSetCatalog | None = None
    ) -> None:
        """Initialize DefinitionValidation and its configuration state.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
            sets: Named selections shared by editors and validation for this definition.
        """
        self.problem = problem
        self.sets = sets if sets is not None else PartSetCatalog(problem)
        self.errors: dict[int | str, list[str]] = {}

    def add(self, owner: object, key: str, **values: object) -> None:
        """Add the DefinitionValidation state.

        Args:
            owner (object): Owning definition node or collection.
            key (str): Lookup key identifying the requested field or registered item.
            **values: Additional keyword arguments accepted by the shared interface.
        """
        message = tr(f"ui.validation.{key}", **values)
        identity = owner if isinstance(owner, str) else id(owner)
        messages = self.errors.setdefault(identity, [])
        if message not in messages:
            messages.append(message)

    literal = staticmethod(ast.literal_eval)

    def field(self, owner: object, spec: FieldSpec, value: object) -> None:
        """Return field.

        Args:
            owner (object): Owning definition node or collection.
            spec (FieldSpec): Field or interface schema describing valid values and available
                controls.
            value (object): Value assigned to or evaluated for the selected field.
        """
        if spec.hidden or spec.read_only:
            return
        label = (
            tr(spec.label_key) if spec.label_key.startswith("ui.") else spec.label_key
        )
        numeric = spec.type in {"float", "int", "vec3", "vec6", "vecN", "mat", "dofs"}
        if isinstance(value, str) and numeric:
            self.add(owner, "number", field=label)
            return
        if spec.type in {"int", "float"}:
            if (
                not isinstance(value, Real)
                or isinstance(value, bool)
                or not math.isfinite(value)
            ):
                self.add(owner, "number", field=label)
            elif spec.type == "int" and int(value) != value:
                self.add(owner, "integer", field=label)
            elif (spec.minimum is not None and value < spec.minimum) or (
                spec.maximum is not None and value > spec.maximum
            ):
                self.add(
                    owner,
                    "range",
                    field=label,
                    minimum=spec.minimum if spec.minimum is not None else "−∞",
                    maximum=spec.maximum if spec.maximum is not None else "+∞",
                )
        elif spec.type == "combo" and spec.choices and value not in spec.choices:
            self.add(owner, "choice", field=label)
        elif spec.type in {"vec3", "vec6", "vecN", "mat", "dofs"}:
            size = {"vec3": 3, "vec6": 6}.get(spec.type)
            if not isinstance(value, (list, tuple)) or (
                size is not None and len(value) != size
            ):
                if size is None:
                    self.add(owner, "sequence", field=label)
                else:
                    self.add(owner, "vector", field=label, size=size)
                return
            # Device names and solver task groups are string sequences.
            if spec.key in {"process_devices", "task_step_list"}:
                return
            for entry in value:
                if spec.type == "mat":
                    self.field(
                        owner, FieldSpec(spec.key, spec.label_key, "vecN"), entry
                    )
                else:
                    self.field(
                        owner,
                        FieldSpec(
                            spec.key,
                            spec.label_key,
                            "int"
                            if spec.ints or spec.type == "dofs"
                            else spec.item_type,
                            minimum=spec.minimum,
                            maximum=spec.maximum,
                        ),
                        entry,
                    )
            if spec.type == "dofs" and any(
                isinstance(v, Real) and v not in range(6) for v in value
            ):
                self.add(owner, "choice", field=label)
        elif spec.type == "file" and (
            not isinstance(value, str)
            or not value.strip()
            or not Path(value).expanduser().is_file()
        ):
            self.add(owner, "asset", field=label)

    def names(self, nodes: list[Node]) -> None:
        """Check the uniqueness of names in the task and result directories.

        Args:
            nodes: Nodes sharing one namespace.

        Returns:
            None. Errors are recorded on the affected nodes.
        """
        counts = Counter(node.name.casefold() for node in nodes)
        for node in nodes:
            if not node.name.strip():
                self.add(node, "required", field="name")
            elif node.name != sanitize_name(node.name):
                self.add(node, "portable_name", name=node.name)
            if counts[node.name.casefold()] > 1:
                self.add(node, "duplicate", name=node.name)

    def node(self, node: Node) -> None:
        """Return node.

        Args:
            node (Node): Definition node being inspected or edited.
        """
        try:
            if isinstance(node, (FEAComponentNode, MaterialNode)):
                fields = fields_for_node(node, self.problem, sets=self.sets)[0]
            else:
                fields = node.fields
        except KeyError:
            self.add(node, "choice", field="material_model")
            fields = ()
        for spec in fields:
            self.field(node, spec, node.get_field(spec.key))
            if node.kind == "surface" and spec.key == "r0":
                radius = node.get_field(spec.key)
                if (
                    isinstance(radius, Real)
                    and not isinstance(radius, bool)
                    and radius == 0
                ):
                    self.add(node, "positive", field=tr(spec.label_key))
            if spec.key == "bounding_box":
                value = node.get_field(spec.key)
                if (
                    isinstance(value, (list, tuple))
                    and len(value) == 6
                    and all(isinstance(v, Real) for v in value)
                    and any(value[index] >= value[index + 1] for index in (0, 2, 4))
                ):
                    self.add(node, "bounding_box")
        if node.kind == "part" and not node.instances:
            self.add(node, "required", field="instances")
        if isinstance(node, FEAComponentNode):
            if (
                node.type in {"SphericalJoint", "SingleDoFJoint"}
                and node.rp_name1
                and node.rp_name1 == node.rp_name2
            ):
                self.add(node, "joint_endpoints")
            for spec in fields:
                name = node.get_field(spec.key)
                candidates = None
                if spec.key in INSTANCE_REFERENCE_FIELDS:
                    candidates = self.problem.instance_names()
                elif spec.key in REFERENCE_POINT_FIELDS:
                    candidates = self.problem.reference_point_names()
                elif node.type == "PenaltyDoF" and spec.key == "obj_name":
                    from .fields import penalty_targets

                    candidates = list(penalty_targets(self.problem, node))
                if candidates is not None and name not in candidates:
                    self.add(node, "reference", field=tr(spec.label_key), name=name)
                elif (
                    spec.key
                    in {
                        "surface_name",
                        "surface_name1",
                        "surface_name2",
                        "set_nodes_name",
                        "element_name",
                        "obj_name",
                    }
                    and not name
                ):
                    self.add(node, "required", field=tr(spec.label_key))
                elif spec.key in {
                    "surface_name",
                    "surface_name1",
                    "surface_name2",
                    "set_nodes_name",
                }:
                    suffix = spec.key[-1] if spec.key[-1] in "12" else ""
                    part = self.problem.part_for_instance(
                        node.reference_name("instance_name" + suffix)
                    )
                    if isinstance(part, BoundaryPartNode):
                        try:
                            sets = PartSetCatalog.boundary(part, self.problem)
                        except ValueError:
                            continue  # The invalid face map is reported on its asset node.
                        available = (
                            sets.nodes
                            if spec.key == "set_nodes_name"
                            else sets.surfaces
                        )
                        if name not in available:
                            self.add(
                                node, "reference", field=tr(spec.label_key), name=name
                            )
        if isinstance(node, MaterialNode) and node.part not in self.problem.parts():
            self.add(node, "reference", field="part_name", name=node.part_name)
        if (
            isinstance(node, StepImportOperationNode)
            and not node.data
            and not getattr(node, "file", "")
        ):
            self.add(node, "asset", field="STEP")
        if isinstance(node, BoundaryPartNode) and not node.surfaces:
            self.add(node, "required", field="surfaces")
        if isinstance(node, CADPartNode):
            if not node.operations:
                self.add(node, "required", field="operations")
            ids = Counter(op.operation_id for op in node.operations)
            for index, op in enumerate(node.operations):
                if not op.operation_id:
                    self.add(op, "required", field="operation_id")
                elif ids[op.operation_id] > 1:
                    self.add(op, "duplicate", name=op.operation_id)
                available = {
                    prior.operation_id
                    for prior in node.live_cad_operations(node.operations[:index])
                }
                for key in ("object_id", "tool_id", "input_id"):
                    if op.has_field(key) and op.get_field(key) not in available:
                        self.add(op, "reference", field=key, name=op.get_field(key))

    def _displacement(
        self, owner: object, term: dict, *, variable: bool = False
    ) -> None:
        for field, choices in (
            ("reference_point", self.problem.reference_point_names()),
            ("step", self.problem.steps.step_values if self.problem.steps else ()),
        ):
            key = field if variable else field + "_name"
            if term.get(key) not in choices:
                self.add(owner, "reference", field=key, name=term.get(key) or "—")
        if term.get("component") not in dict(
            CONSTANT.UI.OBJECTIVE.DISPLACEMENT_COMPONENTS
        ):
            self.add(owner, "choice", field="component")

    def _python_variable(self, owner: Node, variable: dict, label: str) -> None:
        cases = self.problem.steps.step_values if self.problem.steps else {}
        selected = variable.get("steps", [])
        if not selected or len(selected) != len(set(selected)):
            self.add(owner, "choice", field=f"{label}.steps")
        for step in selected:
            if step not in cases:
                self.add(owner, "reference", field=f"{label}.steps", name=step)
        loads = {
            load.name: load.num_values for load in self.problem.amplitude_components()
        }
        seen = set()
        for pair in variable.get("loads", []):
            if (
                not isinstance(pair, list)
                or len(pair) != 2
                or not isinstance(pair[0], str)
                or type(pair[1]) is not int
                or not 0 <= pair[1] < loads.get(pair[0], 0)
                or tuple(pair) in seen
            ):
                self.add(owner, "choice", field=f"{label}.loads")
                break
            seen.add(tuple(pair))
        if ("source" in variable) == ("file" in variable):
            self.add(owner, "choice", field=f"{label}.file / source")
            return
        if "file" in variable:
            if not Path(variable["file"]).expanduser().is_file():
                self.add(owner, "asset", field=variable["file"] or label)
            return  # The CLI checks external script syntax at launch.
        try:
            tree = ast.parse(variable["source"])
            if not any(
                isinstance(n, ast.FunctionDef) and n.name == variable.get("function")
                for n in tree.body
            ):
                self.add(owner, "reference", field=label, name=variable.get("function"))
        except (SyntaxError, ValueError, TypeError) as error:
            self.add(owner, "code", reason=str(error))

    def objectives(self) -> None:
        """Check either a named scalar expression or the weighted term list.

        Returns:
            None. Validation never runs user code.
        """
        objective = self.problem.objective
        if objective is None:
            return
        function = objective.objective_function
        if function is not None:
            variables = function.get("variables", {})
            used = expression_names(function.get("expression", ""))
            if not used:
                self.add(objective, "choice", field="expression")
            for name in sorted(used - variables.keys()):
                self.add(objective, "reference", field="expression", name=name)
            for name, variable in variables.items():
                if name not in used:
                    self.add(objective, "reference", field="expression", name=name)
                if variable.get("type") == "displacement":
                    self._displacement(objective, variable, variable=True)
                elif variable.get("type") == "python":
                    if not variable.get("function", "").isidentifier():
                        self.add(objective, "identifier", name=variable.get("function"))
                    self._python_variable(objective, variable, name)
                else:
                    self.add(objective, "choice", field=f"{name}.type")
            return

        used_names = {
            f"objective_{index}" for index in range(len(objective.objective_terms))
        }
        for index, term in enumerate(objective.metrics_terms):
            name = term.get("name") or str(index)
            if name in used_names:
                self.add(term, "duplicate", name=name)
            used_names.add(name)
            self._displacement(term, term)
        for value in objective.jacobian_needed:
            name = value.name if isinstance(value, Node) else value
            if name not in {node.name for node in self.problem.amplitude_components()}:
                self.add(objective, "reference", field="jacobian_needed", name=name)
        positive = False
        for term in objective.objective_terms:
            weight = term.get("weight", 1)
            if not isinstance(weight, Real) or not math.isfinite(weight) or weight < 0:
                self.add(term, "weight")
            elif weight > 0:
                positive = True
            if term.get("type") == "displacement":
                self._displacement(term, term)
                if term.get("direction") not in {"maximize", "minimize", "target"}:
                    self.add(term, "choice", field="direction")
                if term.get("direction") == "target":
                    self.field(
                        term, FieldSpec("target", "target", "float"), term.get("target")
                    )
            elif term.get("type") == "workspace":
                try:
                    spec = workspace_spec(term, self.problem)
                    names = term.get("case_names", [])
                    if len(names) != len(spec["points"]) or any(
                        name not in self.problem.steps.step_values for name in names
                    ):
                        self.add(term, "choice", field="case_names")
                    scale = float(term.get("normalization", 1))
                    if scale <= 0 or not math.isfinite(scale):
                        self.add(term, "positive", field="normalization")
                except (ValueError, TypeError, KeyError) as error:
                    self.add(term, "definition", reason=str(error))
            else:
                self.add(term, "choice", field="type")
        if not positive:
            self.add(objective, "weight")

    def steps(self) -> None:
        """Return steps."""
        steps = self.problem.steps
        if steps is None:
            return
        if not steps.step_values:
            self.add(steps, "required", field="load_cases")
        loads = {node.name: node for node in self.problem.amplitude_components()}
        counts = Counter(name.casefold() for name in steps.step_values)
        for name, values in steps.step_values.items():
            if not name.strip():
                self.add(values, "required", field="name")
            elif name != sanitize_name(name):
                self.add(values, "portable_name", name=name)
            if counts[name.casefold()] > 1:
                self.add(values, "duplicate", name=name)
            for key, value in values.items():
                load_name = key.name if isinstance(key, Node) else key
                load = loads.get(load_name)
                if load is None:
                    self.add(values, "reference", field=name, name=load_name)
                else:
                    self.field(
                        values,
                        FieldSpec(
                            name, name, "vec6" if load.num_values == 6 else "vecN"
                        ),
                        value,
                    )
                    if (
                        isinstance(value, (list, tuple))
                        and len(value) != load.num_values
                    ):
                        self.add(
                            values,
                            "vector",
                            field=f"{name}/{load_name}",
                            size=load.num_values,
                        )
                    elif load.type in {
                        "SphericalJoint",
                        "SingleDoFJoint",
                    } and isinstance(value, (list, tuple)):
                        try:
                            scalars = [
                                self.literal(v) if isinstance(v, str) else v
                                for v in value
                            ]
                        except (ValueError, SyntaxError, ArithmeticError):
                            continue  # Already reported by the field validator.
                        issue = joint_parameter_issue(load.type, scalars)
                        if issue:
                            self.add(values, issue, name=load_name)
        solver = self.problem.solver
        if solver is not None:
            registered: set[str] = set()
            for group in solver.task_step_list:
                if not isinstance(group, (list, tuple)):
                    self.add(solver, "choice", field="task_step_list")
                    continue
                for name in group:
                    if name not in steps.step_values:
                        self.add(solver, "reference", field="task_step_list", name=name)
                    elif name in registered:
                        self.add(solver, "duplicate", name=name)
                    registered.add(name)

    def initial_curvature(
        self,
        owner: object,
        part: Node | None,
        limit: float,
    ) -> None:
        """Check analytic construction profiles without running user definitions.

        The reported value estimates the initial geometry, not the maximum curvature of the fitted
        spline. For a perturbed cylinder, the profile's crest at z=0 already supplies a lower bound
        on its maximum curvature.

        Args:
            owner (object): Owning definition node or collection.
            part (Node | None): Part whose geometry, mesh, or named sets are processed.
            limit (float): Upper bound or constraint limit used by the selected operation.
        """
        if not isinstance(part, BoundaryPartNode):
            return
        for index, surface in enumerate(part.surfaces):
            if not surface.is_updatable:
                continue
            factor = {
                "bsp_cylinder": 1.0,
                "cpgeo_cylinder": 1.0,
                "cpgeo_sphere": 2.0,
            }.get(surface.type)
            if factor is None:
                continue
            try:
                radius = surface.r0
                radius = self.literal(radius) if isinstance(radius, str) else radius
                if (
                    not isinstance(radius, Real)
                    or isinstance(radius, bool)
                    or not math.isfinite(radius)
                    or radius <= 0
                ):
                    continue
                curvature = factor / radius**2
                if surface.type != "cpgeo_sphere":
                    wavelength = surface.perturbation_L
                    wavelength = (
                        self.literal(wavelength)
                        if isinstance(wavelength, str)
                        else wavelength
                    )
                    if not isinstance(wavelength, Real) or not math.isfinite(
                        wavelength
                    ):
                        continue
                    if wavelength > 0:
                        amplitude_ratio = (
                            CONSTANT.KERNEL.SURFACE.CYLINDER_INITIAL_PERTURBATION_RATIO
                        )
                        crest_radius = radius * (1 + amplitude_ratio)
                        axial_curvature = (
                            radius * amplitude_ratio * (math.tau / wavelength) ** 2
                        )
                        curvature = 1 / crest_radius**2 + axial_curvature**2
            except (ValueError, SyntaxError, ArithmeticError):
                continue  # Invalid numeric definitions are reported by their fields.
            if curvature > limit and not math.isclose(curvature, limit):
                values = {
                    "surface": f"{part.name}/surface_{index}",
                    "actual": f"{curvature:.6g}",
                    "limit": f"{limit:.6g}",
                }
                self.add(owner, "initial_curvature", **values)
                self.add(surface, "initial_curvature", **values)

    def updaters(self) -> None:
        """Return updaters."""
        updater = self.problem.updater
        if updater is None:
            return
        if not updater.geometry and not updater.materials:
            self.add(updater, "required", field="optimizers")
        for group, configs in (
            ("geometry", updater.geometry),
            ("materials", updater.materials),
        ):
            for cfg in configs:
                target = (
                    self.problem.config_part_node(cfg)
                    if group == "geometry"
                    else self.problem.config_material_node(cfg)
                )
                if target is None or target not in (
                    self.problem.parts()
                    if group == "geometry"
                    else self.problem.material_nodes()
                ):
                    self.add(cfg, "required", field="target")
                self.field(
                    cfg,
                    FieldSpec("max_step_iter", "max_step_iter", "int", minimum=1),
                    cfg.get("max_step_iter", 50),
                )
                self.field(
                    cfg,
                    FieldSpec("max_step_length", "max_step_length", "float", minimum=0),
                    cfg.get("max_step_length", 0.5 if group == "geometry" else 1.0),
                )
                item = cfg.get("update_strategy", strategy_config(group))
                spec = strategy_specs(group).get(item.get("type"))
                if spec is None:
                    self.add(cfg, "choice", field=tr("ui.strategies.update_strategy"))
                else:
                    for field in spec.fields:
                        self.field(
                            cfg,
                            field,
                            item.get("params", {}).get(field.key, field.new_default()),
                        )
                    if spec.name == "AdaptiveShapeUpdate":
                        values = {
                            field.key: item.get("params", {}).get(
                                field.key, field.new_default()
                            )
                            for field in spec.fields
                        }
                        if all(isinstance(value, Real) for value in values.values()):
                            if (
                                not 0
                                <= values["final_tolerance"]
                                <= values["initial_tolerance"]
                                < 1 / 3
                            ):
                                self.add(
                                    cfg,
                                    "definition",
                                    reason="0 ≤ final_tolerance ≤ initial_tolerance < 1/3",
                                )
                            if values["weight_change_limit"] <= 1:
                                self.add(
                                    cfg, "definition", reason="weight_change_limit > 1"
                                )
                            for key in ("tightening_increment", "violation_tolerance"):
                                if values[key] <= 0:
                                    self.add(cfg, "positive", field=key)
                for key, category in (
                    ("objective_functions", "objectives"),
                    ("constraints", "constraints"),
                    ("symmetry_constraints", "symmetry"),
                ):
                    for item in cfg.get(key, []):
                        catalog = (
                            SURFACE_SYMMETRY_CONSTRAINTS
                            if category == "symmetry"
                            else UPDATER_CATALOG[category]
                        )
                        spec = catalog.get(item.get("type"))
                        item_fields = spec.fields if spec is not None else ()
                        if spec is not None:
                            for field in item_fields:
                                if (
                                    item.get("type") == "VolFrac"
                                    and field.key == "elementname"
                                ):
                                    name = item.get("params", {}).get(
                                        field.key, field.new_default()
                                    )
                                    part = (
                                        target.part
                                        if isinstance(target, MaterialNode)
                                        else None
                                    )
                                    if (
                                        name
                                        and name
                                        not in self.sets.for_part(part).elements
                                    ):
                                        self.add(
                                            item,
                                            "reference",
                                            field=tr(field.label_key),
                                            name=name,
                                        )
                                self.field(
                                    item,
                                    field,
                                    item.get("params", {}).get(
                                        field.key, field.new_default()
                                    ),
                                )
                        else:
                            self.add(item, "choice", field="type")
                            continue
                        if category == "symmetry" and isinstance(
                            target, BoundaryPartNode
                        ):
                            keys = ["surface_index"]
                            if item["type"].endswith("Relation"):
                                keys.append("related_surface_index")
                            for key in keys:
                                index = item.get(key)
                                if (
                                    type(index) is not int
                                    or not 0 <= index < len(target.surfaces)
                                    or surface_factory_for_type(
                                        target.surfaces[index].surface_type
                                    )
                                    != spec.factory
                                ):
                                    self.add(item, "choice", field=key)
                        if item["type"] == "Fairness":
                            limit = item.get("params", {}).get("max_curvature")
                            if isinstance(limit, Real) and limit > 0:
                                self.initial_curvature(item, target, limit)
                            else:
                                self.add(item, "positive", field="max_curvature")

    def collect(self) -> dict[int | str, list[str]]:
        """Collect the DefinitionValidation state.

        Returns:
            dict[int | str, list[str]]: Validation messages grouped by model node or section.
        """
        problem = self.problem
        for node in problem.root.iter_nodes():
            self.node(node)
        for nodes in (
            problem.parts(),
            [instance for part in problem.parts() for instance in part.instances],
            problem.fea_components(),
            problem.material_nodes(),
        ):
            self.names(nodes)
        if problem.geometry is not None and not problem.parts():
            self.add(problem.geometry, "required", field="parts")
        if problem.materials is not None and not problem.material_nodes():
            self.add(problem.materials, "required", field="materials")
        self.steps()
        self.objectives()
        self.updaters()
        return self.errors
