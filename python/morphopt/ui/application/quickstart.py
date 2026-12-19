"""Build editable optimization definitions from design intent, independently of Qt."""

from __future__ import annotations

import math
from copy import deepcopy
from dataclasses import asdict, dataclass, field
from textwrap import indent

from ...constants import CONSTANT
from ..codegen.workspace import workspace_integral_body
from ..i18n import localized_message
from ..model.chamberlayout import ChamberLayer, LayeredChambers
from ..model.configuration import (
    geometry_updater_config,
    materials_updater_config,
    updater_constraint,
)
from ..model.problem import (
    CADOperationNode,
    FEAComponentNode,
    GeometryNode,
    LoadsNode,
    MaterialNode,
    MaterialsNode,
    ObjectiveNode,
    PartNode,
    ProblemDefinition,
    SolverNode,
    StepsNode,
    SurfaceNode,
    UpdaterNode,
)
from .load_cases import synchronize_workspaces, workspace_spec

# key, localized label key, selected tip DOFs
GOALS = {
    "bend": ("ui.quickstart.goal.bend", (0,)),
    "extend": ("ui.quickstart.goal.extend", (2,)),
    "twist": ("ui.quickstart.goal.twist", (5,)),
    "workspace_plane": ("ui.quickstart.goal.workspace_plane", (0, 2)),
    "workspace_space": ("ui.quickstart.goal.workspace_space", (0, 1, 2)),
    "workspace_rotation": ("ui.quickstart.goal.workspace_rotation", (3, 4, 5)),
    "workspace_pose": ("ui.quickstart.goal.workspace_pose", (0, 2, 4)),
    "contact": ("ui.quickstart.goal.contact", (0,)),
    "stiffness": ("ui.quickstart.goal.stiffness", (2,)),
}


@dataclass
class QuickstartObjective:
    """Describe one physical objective selected in the quick-start wizard."""

    kind: str = "bend"
    weight: float = CONSTANT.UI.QUICKSTART.DEFAULT.OBJECTIVE_WEIGHT
    target: float = CONSTANT.UI.QUICKSTART.DEFAULT.OBJECTIVE_TARGET
    pressures_kpa: dict[int, float] = field(
        default_factory=lambda: dict(
            enumerate(CONSTANT.UI.QUICKSTART.DEFAULT.PRESSURES_KPA, start=1)
        )
    )
    workspace_channels: list[int] = field(
        default_factory=lambda: list(CONSTANT.UI.QUICKSTART.DEFAULT.WORKSPACE_CHANNELS)
    )
    workspace_pressure_kpa: float = (
        CONSTANT.UI.QUICKSTART.DEFAULT.WORKSPACE_PRESSURE_KPA
    )
    gauss_order: int = CONSTANT.UI.QUICKSTART.DEFAULT.GAUSS_ORDER
    force_n: float = CONSTANT.UI.QUICKSTART.DEFAULT.FORCE_N

    @property
    def is_workspace(self):
        """Handle is workspace for QuickstartObjective."""
        return self.kind.startswith("workspace_")


@dataclass
class QuickstartOptions:
    """Collect geometry, load, material, objective, and optimization settings for a quick-start
    task.
    """

    method: str = "shapeopt"
    label: str = "Quickstart"
    result_folder: str = ".results/"
    length: float = CONSTANT.UI.QUICKSTART.DEFAULT.LENGTH
    radius: float = CONSTANT.UI.QUICKSTART.DEFAULT.BODY_RADIUS
    layers: list[ChamberLayer] = field(default_factory=lambda: [ChamberLayer()])
    wall: float = CONSTANT.UI.QUICKSTART.DEFAULT.WALL
    objectives: list[QuickstartObjective] = field(
        default_factory=lambda: [QuickstartObjective()]
    )
    mesh_size: float = CONSTANT.UI.QUICKSTART.DEFAULT.MESH_SIZE
    mu: float = CONSTANT.UI.QUICKSTART.DEFAULT.MATERIAL_MU
    kappa: float = CONSTANT.UI.QUICKSTART.DEFAULT.MATERIAL_KAPPA
    optimize_outer: bool = True
    height: float = CONSTANT.UI.QUICKSTART.DEFAULT.BOX_HEIGHT
    depth: float = CONSTANT.UI.QUICKSTART.DEFAULT.BOX_DEPTH
    volume_fraction: float = CONSTANT.UI.QUICKSTART.DEFAULT.VOLUME_FRACTION

    @property
    def total_length(self):
        """Handle total length for QuickstartOptions."""
        return (
            sum(layer.length for layer in self.layers)
            if self.method == "shapeopt"
            else self.length
        )

    @property
    def chambers(self):
        """Handle chambers for QuickstartOptions."""
        return sum(layer.chambers for layer in self.layers)

    @property
    def channel_ids(self):
        """Handle channel ids for QuickstartOptions."""
        return sorted(
            {channel for layer in self.layers for channel in layer.pressure_channels}
        )

    @property
    def channel_members(self):
        """Handle channel members for QuickstartOptions."""
        members = {}
        chamber_index = 1
        for layer in self.layers:
            for channel in layer.pressure_channels:
                members.setdefault(channel, []).append(chamber_index)
                chamber_index += 1
        return members

    @classmethod
    def for_method(cls, method):
        """Handle for method for QuickstartOptions.

        Args:
            method: Quick-start model family selecting the available geometry and objective
                templates.
        """
        if method == "simp":
            return cls(
                method="simp",
                length=CONSTANT.UI.QUICKSTART.DEFAULT.SIMP_LENGTH,
                mu=CONSTANT.UI.QUICKSTART.DEFAULT.SIMP_MU,
                kappa=CONSTANT.UI.QUICKSTART.DEFAULT.SIMP_KAPPA,
                objectives=[QuickstartObjective(kind="stiffness")],
            )
        if method == "shapeopt":
            return cls()
        raise ValueError(
            localized_message("ui.errors.quickstart.select_an_optimization_method")
        )

    @classmethod
    def from_problem(cls, problem):
        """Handle from problem for QuickstartOptions.

        Args:
            problem: Editable problem definition shared by the UI application services.
        """
        if problem.quickstart:
            data = deepcopy(problem.quickstart)
            data["layers"] = [ChamberLayer(**layer) for layer in data["layers"]]
            for objective in data["objectives"]:
                objective["pressures_kpa"] = {
                    int(channel): value
                    for channel, value in objective["pressures_kpa"].items()
                }
            data["objectives"] = [
                QuickstartObjective(**item) for item in data["objectives"]
            ]
            return cls(**data)
        updater = problem.updater
        method = (
            "simp"
            if updater and updater.materials and not updater.geometry
            else "shapeopt"
        )
        return cls.for_method(method)

    def geometry_layout(self):
        """Handle geometry layout for QuickstartOptions."""
        return LayeredChambers(self.layers, self.radius, self.wall)

    def validate(self):
        """Validate the QuickstartOptions state."""
        if self.method not in ("shapeopt", "simp"):
            raise ValueError(
                localized_message("ui.errors.quickstart.select_an_optimization_method")
            )
        if not self.label.strip() or not self.result_folder.strip():
            raise ValueError(
                localized_message("ui.errors.quickstart.enter_a_name_and_output_folder")
            )
        if (
            not CONSTANT.UI.QUICKSTART.LIMITS.OBJECTIVE_MIN_COUNT
            <= len(self.objectives)
            <= CONSTANT.UI.QUICKSTART.LIMITS.OBJECTIVE_MAX_COUNT
        ):
            raise ValueError(
                localized_message(
                    "ui.errors.quickstart.add_1_8_objective_terms",
                    value_0=CONSTANT.UI.QUICKSTART.LIMITS.OBJECTIVE_MIN_COUNT,
                    value_1=CONSTANT.UI.QUICKSTART.LIMITS.OBJECTIVE_MAX_COUNT,
                )
            )
        if any(
            not math.isfinite(obj.weight) or obj.weight < 0 for obj in self.objectives
        ):
            raise ValueError(
                localized_message(
                    "ui.errors.quickstart.objective_weights_must_be_finite_and_nonnegative"
                )
            )
        if sum(obj.weight for obj in self.objectives) <= 0:
            raise ValueError(
                localized_message(
                    "ui.errors.quickstart.at_least_one_objective_weight_must_be_positive"
                )
            )
        allowed = (
            (set(GOALS) - {"stiffness"})
            if self.method == "shapeopt"
            else {"stiffness", "bend"}
        )
        for objective in self.objectives:
            if objective.kind not in allowed:
                raise ValueError(
                    localized_message(
                        "ui.errors.quickstart.objective_value_is_unavailable_for_this_method",
                        value_0=objective.kind,
                    )
                )
            if not math.isfinite(objective.weight) or objective.weight < 0:
                raise ValueError(
                    localized_message(
                        "ui.errors.quickstart.objective_weights_must_be_finite_and_nonnegative"
                    )
                )
            if (
                not objective.is_workspace
                and objective.kind != "stiffness"
                and (not math.isfinite(objective.target) or objective.target <= 0)
            ):
                raise ValueError(
                    localized_message(
                        "ui.errors.quickstart.target_values_must_be_positive"
                    )
                )

        for name in ("length", "mesh_size", "mu", "kappa", "height", "depth"):
            value = getattr(self, name)
            if not math.isfinite(value) or value <= 0:
                raise ValueError(
                    localized_message(
                        "ui.errors.quickstart.value_must_be_positive", value_0=name
                    )
                )
        if not 0 < self.volume_fraction < 1:
            raise ValueError(
                localized_message(
                    "ui.errors.quickstart.material_fraction_must_be_between_0_and_1"
                )
            )
        if self.method == "simp":
            cells = (
                math.ceil(self.length / self.mesh_size)
                * math.ceil(self.height / self.mesh_size)
                * math.ceil(self.depth / self.mesh_size)
            )
            if cells > CONSTANT.UI.QUICKSTART.LIMITS.SIMP_MAX_ELEMENT_COUNT:
                raise ValueError(
                    localized_message("ui.errors.quickstart.increase_the_mesh_size")
                )
            for objective in self.objectives:
                if not math.isfinite(objective.force_n) or objective.force_n <= 0:
                    raise ValueError(
                        localized_message(
                            "ui.errors.quickstart.topology_load_magnitudes_must_be_positive"
                        )
                    )
            return

        if (
            not math.isfinite(self.radius)
            or self.radius <= 0
            or not math.isfinite(self.wall)
            or self.wall <= 0
        ):
            raise ValueError(
                localized_message(
                    "ui.errors.quickstart.body_radius_and_wall_thickness_must_be_positive"
                )
            )
        self.geometry_layout()
        for objective in self.objectives:
            if objective.is_workspace:
                dimensions = len(GOALS[objective.kind][1])
                selected = objective.workspace_channels
                if (
                    not math.isfinite(objective.workspace_pressure_kpa)
                    or objective.workspace_pressure_kpa <= 0
                ):
                    raise ValueError(
                        localized_message(
                            "ui.errors.quickstart.workspace_pressure_limits_must_be_positive"
                        )
                    )
                if not isinstance(objective.gauss_order, int) or not (
                    CONSTANT.UI.QUICKSTART.LIMITS.WORKSPACE_GAUSS_ORDER_MIN
                    <= objective.gauss_order
                    <= CONSTANT.UI.QUICKSTART.LIMITS.WORKSPACE_GAUSS_ORDER_MAX
                ):
                    raise ValueError(
                        localized_message(
                            "ui.errors.quickstart.select_1_8_gaussian_points_per_free_boundary_coordinate",
                            value_0=CONSTANT.UI.QUICKSTART.LIMITS.WORKSPACE_GAUSS_ORDER_MIN,
                            value_1=CONSTANT.UI.QUICKSTART.LIMITS.WORKSPACE_GAUSS_ORDER_MAX,
                        )
                    )
                if len(self.channel_ids) < dimensions:
                    raise ValueError(
                        localized_message(
                            "ui.errors.quickstart.this_workspace_needs_value_independent_inputs_but_the_design_has",
                            value_0=dimensions,
                            value_1=len(self.channel_ids),
                        )
                    )
                if (
                    len(selected) != dimensions
                    or len(set(selected)) != dimensions
                    or not set(selected).issubset(self.channel_ids)
                ):
                    raise ValueError(
                        localized_message(
                            "ui.errors.quickstart.select_value_valid_distinct_pressure_channels_chambers_on_one_channel",
                            value_0=dimensions,
                        )
                    )
            else:
                for channel, pressure in objective.pressures_kpa.items():
                    if channel not in self.channel_ids:
                        raise ValueError(
                            localized_message(
                                "ui.errors.quickstart.load_case_references_unknown_channel_value",
                                value_0=channel,
                            )
                        )
                    if not math.isfinite(pressure) or pressure < 0:
                        raise ValueError(
                            localized_message(
                                "ui.errors.quickstart.load_pressures_must_be_finite_and_nonnegative"
                            )
                        )


def build_quickstart(options: QuickstartOptions) -> ProblemDefinition:
    """Create a runnable optimization problem from the quickstart form.

    Args:
        options (QuickstartOptions): Options passed to the selected model, renderer, or export
            operation.

    Returns:
        ProblemDefinition: Editable model populated with the chosen geometry, loads, objectives and
            update settings.
    """
    options.validate()
    problem = ProblemDefinition(
        label=options.label.strip(),
        result_folder=options.result_folder.strip(),
    )
    problem.quickstart = asdict(options)
    # JSON stores object keys as strings. Keep in-memory and reopened documents identical.
    for objective in problem.quickstart["objectives"]:
        objective["pressures_kpa"] = {
            str(channel): pressure
            for channel, pressure in objective["pressures_kpa"].items()
        }
    geometry, loads, materials = (
        GeometryNode(name="Geometry"),
        LoadsNode(name="Loads"),
        MaterialsNode(name="Materials"),
    )
    problem.root.add_section(geometry)
    problem.root.add_section(loads)
    generate = _shape if options.method == "shapeopt" else _topology
    step_values, objective_terms, metrics, jacobians, updater = generate(
        options, geometry, loads, materials
    )
    problem.root.add_section(
        StepsNode(
            name="Load steps",
            params={"step_values": step_values},
        )
    )
    problem.root.add_section(materials)
    problem.root.add_section(
        ObjectiveNode(
            name="Objective Function",
            params={
                "objective_terms": objective_terms,
                "metrics_terms": metrics,
                "jacobian_needed": jacobians,
            },
        )
    )
    problem.root.add_section(SolverNode())
    problem.root.add_section(updater)
    problem.resolve_references()
    problem.align_surface_dependent_state()
    synchronize_workspaces(problem)
    if any(term["type"] == "contact" for term in objective_terms):
        objective = problem.objective
        objective.objective_function = _contact_objective(problem)
        objective.objective_terms.clear()
        objective.metrics_terms.clear()
        objective.jacobian_needed.clear()
    return problem


def _common_loads(
    loads, length, fixed="surface_0_Bottom", tip="surface_0_Head", location=None
):
    loads.add_component(
        FEAComponentNode.create(
            "BoundaryCondition",
            name="base_fixed",
            instance_name="body-1",
            set_nodes_name=fixed,
            index_dof=[0, 1, 2],
        )
    )
    loads.add_component(
        FEAComponentNode.create(
            "ReferencePoint",
            name="RP_tip",
            rp_location=location or [0.0, 0.0, length],
        )
    )
    loads.add_component(
        FEAComponentNode.create(
            "Couple",
            name="tip_coupling",
            instance_name="body-1",
            set_nodes_name=tip,
            rp_name="RP_tip",
        )
    )


def _shape_geometry(options, geometry, loads, materials):
    part = PartNode.create(
        "BoundaryPart",
        name="body",
        fea_seed_size=options.mesh_size,
        mesh_order=2,
    )
    geometry.add_part(part)
    seed = min(
        min(layer.radius for layer in options.layers)
        / CONSTANT.UI.QUICKSTART.GENERATION.SHAPE_SEED_RADIUS_DIVISOR,
        options.total_length
        / CONSTANT.UI.QUICKSTART.GENERATION.SHAPE_SEED_LENGTH_DIVISOR,
    )
    part.add_surface(
        SurfaceNode.create(
            "bsp_cylinder",
            r0=options.radius,
            length=options.total_length,
            seed_size=seed,
            perturbation_L=-1.0,
            is_updatable=options.optimize_outer,
        )
    )
    cavities = options.geometry_layout().cavity_specs()
    for index, cavity in enumerate(cavities, 1):
        if cavity.shape == "sphere":
            surface = SurfaceNode.create(
                "cpgeo_sphere",
                r0=cavity.radius,
                seed_size=seed,
                init_location=[cavity.x, cavity.y, cavity.z + cavity.length / 2],
            )
        else:
            surface = SurfaceNode.create(
                "bsp_cylinder",
                r0=cavity.radius,
                length=cavity.length,
                seed_size=seed,
                init_location=[cavity.x, cavity.y, cavity.z],
                perturbation_L=-1.0,
            )
        surface.is_updatable = True
        part.add_surface(surface)
        loads.add_component(
            FEAComponentNode.create(
                "Pressure",
                name=f"pressure_{index}",
                instance_name="body-1",
                surface_name=f"surface_{index}_All",
            )
        )
    _common_loads(loads, options.total_length)
    materials.add_material(
        MaterialNode.create(
            "HomogeneousMaterial",
            name="body_material",
            part_name="body",
            material_model="NeoHookeanLnJ",
            mu=options.mu,
            kappa=options.kappa,
        )
    )
    count = options.chambers + 1
    constraints = [
        updater_constraint("Fairness"),
        updater_constraint(
            "Distance", min_distance=[[options.wall] * count for _ in range(count)]
        ),
        updater_constraint(
            "Cylinder",
            radius=options.radius,
            height=options.total_length,
            bottom=0.0,
        ),
    ]
    updater = UpdaterNode(
        name="Updater",
        params={
            "geometry": [
                geometry_updater_config(
                    part_name="body",
                    max_step_iter=CONSTANT.UI.QUICKSTART.DEFAULT.GEOMETRY_MAX_STEP_ITERATIONS,
                    constraints=tuple(constraints),
                )
            ],
            "materials": [],
        },
    )
    return cavities, updater


def _shape(options, geometry, loads, materials):
    cavities, updater = _shape_geometry(options, geometry, loads, materials)
    pressures = [f"pressure_{index}" for index in range(1, len(cavities) + 1)]
    if any(objective.kind == "contact" for objective in options.objectives):
        _contact_setup(options, geometry, loads, materials)

    steps, signatures = {}, {}
    terms, metrics, jacobians = [], [], []
    for index, objective in enumerate(options.objectives):
        if objective.is_workspace:
            span = objective.workspace_pressure_kpa / 1000
            inputs = []
            for channel in objective.workspace_channels:
                names = [
                    name
                    for name, cavity in zip(pressures, cavities, strict=True)
                    if cavity.pressure_channel == channel
                ]
                jacobians.extend(names)
                inputs.append(
                    {"parameters": [[name, 0] for name in names], "upper": span}
                )
            scale = options.total_length ** sum(
                axis < 3 for axis in GOALS[objective.kind][1]
            )
            terms.append(
                {
                    "type": "workspace",
                    "kind": objective.kind,
                    "name": f"workspace_{index + 1}",
                    "reference_point_name": "RP_tip",
                    "gauss_order": objective.gauss_order,
                    "inputs": inputs,
                    "normalization": scale,
                    "weight": objective.weight,
                }
            )
            continue
        amplitudes = tuple(
            objective.pressures_kpa.get(cavity.pressure_channel, 0.0) / 1000
            for cavity in cavities
        )
        if amplitudes not in signatures:
            step = f"load_case_{len(steps) + 1}"
            signatures[amplitudes] = step
            steps[step] = {
                name: [value] for name, value in zip(pressures, amplitudes, strict=True)
            }
        step = signatures[amplitudes]
        target = objective.target
        if objective.kind == "contact":
            terms.append(
                {
                    "type": "contact",
                    "step_name": step,
                    "target": target,
                    "weight": objective.weight / target**2,
                }
            )
            reach = 4 * options.wall
            terms.append(
                _quickstart_displacement_term(
                    step, "ux", reach, 0.1 * objective.weight / reach**2
                )
            )
            continue

        component = {"bend": "ux", "extend": "uz", "twist": "rz"}[objective.kind]
        if objective.kind in {"bend", "twist"}:
            target = math.radians(target)
        weight = objective.weight / target**2
        if objective.kind == "extend":
            for axis in ("ux", "uy"):
                terms.append(_quickstart_displacement_term(step, axis, 0.0, weight))
        terms.append(_quickstart_displacement_term(step, component, target, weight))
        metrics.append(_metric(step, component))
    return steps, terms, metrics, list(dict.fromkeys(jacobians)), updater


def _metric(step: str, component: str) -> dict:
    return {
        "type": "displacement",
        "step_name": step,
        "reference_point_name": "RP_tip",
        "component": component,
    }


def _contact_objective(problem: ProblemDefinition) -> dict:
    """Build a signed sum of script variables for tasks requiring contact force.

    Args:
        problem: Quickstart task with all workspace cases registered.

    Returns:
        A native variable definition with one additive contribution per term.
    """
    variables = {}
    for index, term in enumerate(problem.objective.objective_terms):
        weight = term["weight"]
        loads = []
        if term["type"] == "workspace":
            spec = workspace_spec(term, problem)
            steps = term["case_names"]
            groups = [entry["parameters"] for entry in term["inputs"]]
            loads = [pair for group in groups for pair in group]
            body = workspace_integral_body(
                term["reference_point_name"],
                spec["axes"],
                groups,
                steps,
                spec["weights"],
                spec["tangents"],
                spec["orientations"],
                factor=-weight / term["normalization"],
            )
        else:
            step = term["step_name"]
            steps = [step]
            body = f"state = states[{step!r}]\nassembly = state.apply()\n"
            if term["type"] == "contact":
                body += (
                    "force = assembly.assemble_rgc_force(state.gc)\n"
                    "start, end = assembly.get_rgc_slice('object-1')\n"
                    "response = force[start:end].reshape(-1, 3)[:, 0].sum().abs()\n"
                )
            else:
                axis = dict(CONSTANT.UI.OBJECTIVE.DISPLACEMENT_COMPONENTS)[
                    term["component"]
                ]
                body += (
                    "start, _ = assembly.get_rgc_slice('RP_tip')\n"
                    f"response = assembly.gc_to_rgc(state.gc)[start + {axis}]\n"
                )
            body += f"return {weight!r} * (response - {term['target']!r}).square()"
        source = (
            "import torch\nimport torchfea\n\n\n"
            "def evaluate(states: dict[str, torchfea.StaticSensitivityState]) -> torch.Tensor:\n"
            + indent(body, "    ")
            + "\n"
        )
        variables[f"loss_{index}"] = {
            "type": "python",
            "steps": steps,
            "loads": loads,
            "function": "evaluate",
            "source": source,
        }
    return {"variables": variables, "expression": " + ".join(variables)}


def _quickstart_displacement_term(
    step: str, component: str, target: float, weight: float
):
    return {
        "type": CONSTANT.UI.OBJECTIVE.TYPE_DISPLACEMENT,
        "step_name": step,
        "reference_point_name": "RP_tip",
        "component": component,
        "direction": CONSTANT.UI.OBJECTIVE.DEFAULT_DIRECTION,
        "target": target,
        "weight": weight,
    }


def _contact_setup(options, geometry, loads, materials):
    """Add the contact object, constraints and force metric to the quick-start model.

    Args:
        options: Dimensions and material settings for the contact object.
        geometry: Geometry section receiving the object.
        loads: Load section receiving the contact and restraints.
        materials: Material section receiving the object material.

    Returns:
        None: Updates the supplied problem sections in place.
    """
    object_part = PartNode.create(
        "CADPart",
        name="object",
        exterior_surface="extern",
        mesh_size=options.mesh_size,
    )
    object_part.add_cad_operation(
        CADOperationNode.create(
            "Cylinder",
            "object-cylinder",
            x=2 * options.radius + options.wall,
            y=-options.radius,
            z=(
                CONSTANT.UI.QUICKSTART.GENERATION.CONTACT_OBJECT_Z_FRACTION
                * options.total_length
            ),
            dy=2 * options.radius,
            radius=options.radius,
        )
    )
    geometry.add_part(object_part)
    loads.add_component(
        FEAComponentNode.create(
            "BoundaryCondition",
            name="object_fixed",
            instance_name="object-1",
            set_nodes_name="all",
            index_dof=[0, 1, 2],
        )
    )
    loads.add_component(
        FEAComponentNode.create(
            "Contact",
            name="object_contact",
            instance_name1="body-1",
            surface_name1="surface_0_All",
            instance_name2="object-1",
            surface_name2="extern",
            penalty_threshold_h=min(
                options.wall
                / CONSTANT.UI.QUICKSTART.GENERATION.CONTACT_WALL_THRESHOLD_DIVISOR,
                options.mesh_size,
            ),
        )
    )
    materials.add_material(
        MaterialNode.create(
            "HomogeneousMaterial",
            name="object_material",
            part_name="object",
            material_model="NeoHookeanLnJ",
            mu=options.mu,
            kappa=options.kappa,
        )
    )


def _topology(options, geometry, loads, materials):
    part = PartNode.create(
        "BoxPart",
        name="body",
        exterior_surface="extern",
        length=options.total_length,
        height=options.height,
        depth=options.depth,
        mesh_size=options.mesh_size,
        mesh_order=2,
    )
    geometry.add_part(part)
    _common_loads(
        loads,
        options.total_length,
        fixed="nodes_xmin",
        tip="nodes_xmax",
        location=[options.total_length, options.height / 2, options.depth / 2],
    )
    loads.add_component(
        FEAComponentNode.create("ConcentratedForce", name="tip_force", rp_name="RP_tip")
    )
    materials.add_material(
        MaterialNode.create(
            "SIMP_BSPFieldMaterials",
            name="density",
            part_name="body",
            elementname="C3D8",
            material_model="NeoHookeanLnJ",
            mu=options.mu,
            kappa=options.kappa,
            mumax=options.mu,
            kappamax=options.kappa,
            bounding_box=[
                0.0,
                options.total_length,
                0.0,
                options.height,
                0.0,
                options.depth,
            ],
            degree=CONSTANT.UI.QUICKSTART.GENERATION.SIMP_DEGREE,
            simp_field_resolution=min(
                options.mesh_size,
                min(options.total_length, options.height, options.depth)
                / CONSTANT.UI.QUICKSTART.GENERATION.SIMP_FIELD_RESOLUTION_DIVISOR,
            ),
            initial_ratio=math.log(
                options.volume_fraction / (1 - options.volume_fraction)
            ),
            voidpenalfactor=CONSTANT.KERNEL.SIMP.DEFAULT_VOID_PENALTY_FACTOR,
        )
    )
    updater = UpdaterNode(
        name="Updater",
        params={
            "geometry": [],
            "materials": [
                materials_updater_config(
                    material_name="density",
                    max_step_iter=CONSTANT.KERNEL.SIMP_UPDATE.MAX_STEP_ITERATIONS,
                    constraints=(
                        updater_constraint(
                            "MinValue",
                            xmin=CONSTANT.UI.QUICKSTART.GENERATION.SIMP_VARIABLE_BOUNDS[
                                0
                            ],
                        ),
                        updater_constraint(
                            "MaxValue",
                            xmax=CONSTANT.UI.QUICKSTART.GENERATION.SIMP_VARIABLE_BOUNDS[
                                1
                            ],
                        ),
                        updater_constraint(
                            "VolFrac",
                            volfrac_min=options.volume_fraction,
                            volfrac_max=options.volume_fraction,
                            penalty=CONSTANT.UI.QUICKSTART.GENERATION.SIMP_VOLUME_FRACTION_PENALTY,
                            elementname="C3D8",
                        ),
                    ),
                )
            ],
        },
    )
    steps, signatures = {}, {}
    objective_steps = []
    for objective in options.objectives:
        signature = float(objective.force_n)
        if signature not in signatures:
            signatures[signature] = f"load_case_{len(steps) + 1}"
            steps[signatures[signature]] = {"tip_force": [0.0, 0.0, -signature]}
        objective_steps.append(signatures[signature])
    objective_terms, metrics = [], []
    for objective, step in zip(options.objectives, objective_steps):
        metrics.append(_metric(step, "uz"))
        if objective.kind == "stiffness":
            term = _quickstart_displacement_term(
                step, "uz", 0.0, objective.weight / options.total_length
            )
            term["direction"] = "maximize"
            objective_terms.append(term)
        else:
            objective_terms.append(
                _quickstart_displacement_term(
                    step,
                    "uz",
                    -objective.target,
                    objective.weight / objective.target**2,
                )
            )
    return steps, objective_terms, metrics, [], updater


def available_objectives(method: str) -> list[str]:
    """Return available objectives.

    Args:
        method (str): Quick-start model family selecting the available geometry and objective
            templates.

    Returns:
        list[str]: Available objectives.
    """
    return (
        sorted(set(GOALS) - {"stiffness"})
        if method == "shapeopt"
        else ["stiffness", "bend"]
    )


def select_workspace_channels(members, selected, required: int) -> list[int]:
    """Select workspace channels.

    Args:
        members: Names or indices included in the selection.
        selected: Selection retained or applied while the view is rebuilt.
        required (int): Whether a missing value constitutes a validation error.

    Returns:
        list[int]: Select workspace channels.
    """
    chosen = [channel for channel in selected if channel in members][:required]
    for channel in sorted(members):
        if len(chosen) >= required:
            break
        if channel not in chosen:
            chosen.append(channel)
    return chosen


class ObjectiveDraft:
    """Editable Quickstart terms, with one policy for method/channel changes."""

    def __init__(self, objectives, method: str, members):
        """Initialize ObjectiveDraft and its configuration state.

        Args:
            objectives: Configured physical objectives in evaluation order.
            method (str): Quick-start model family selecting the available geometry and objective
                templates.
            members: Names or indices included in the selection.
        """
        self.method = method
        self.members = {key: list(value) for key, value in members.items()}
        self.objectives = [self.copy(item) for item in objectives]

    @staticmethod
    def copy(objective) -> QuickstartObjective:
        """Copy the ObjectiveDraft state.

        Args:
            objective: Objective configuration whose terms and metric expressions are being
                processed.

        Returns:
            QuickstartObjective: Copy the ObjectiveDraft state.
        """
        from dataclasses import replace

        item = (
            QuickstartObjective(**objective)
            if isinstance(objective, dict)
            else objective
        )
        return replace(
            item,
            pressures_kpa=dict(item.pressures_kpa),
            workspace_channels=list(item.workspace_channels),
        )

    def add(self) -> int:
        """Add the ObjectiveDraft state.

        Returns:
            int: Add the ObjectiveDraft state.
        """
        if len(self.objectives) >= CONSTANT.UI.QUICKSTART.LIMITS.OBJECTIVE_MAX_COUNT:
            raise ValueError(
                localized_message(
                    "ui.errors.quickstart.quickstart_supports_at_most_eight_objective_terms",
                    value_0=CONSTANT.UI.QUICKSTART.LIMITS.OBJECTIVE_MAX_COUNT,
                )
            )
        channels = sorted(self.members)
        configured_pressures = dict(
            enumerate(CONSTANT.UI.QUICKSTART.DEFAULT.PRESSURES_KPA, start=1)
        )
        self.objectives.append(
            QuickstartObjective(
                kind="bend" if self.method == "shapeopt" else "stiffness",
                pressures_kpa={
                    channel: configured_pressures.get(channel, 0.0)
                    for channel in channels
                },
                workspace_channels=channels[:2],
            )
        )
        return len(self.objectives) - 1

    def remove(self, index: int) -> None:
        """Remove the ObjectiveDraft state.

        Args:
            index (int): Zero-based position within the relevant collection.
        """
        self.objectives.pop(index)

    def set_method(self, method: str) -> None:
        """Set method.

        Args:
            method (str): Quick-start model family selecting the available geometry and objective
                templates.
        """
        self.method = method
        allowed = available_objectives(method)
        for objective in self.objectives:
            if objective.kind not in allowed:
                objective.kind = "bend" if method == "shapeopt" else "stiffness"

    def set_channels(self, members) -> None:
        """Set channels.

        Args:
            members: Names or indices included in the selection.
        """
        self.members = {key: list(value) for key, value in members.items()}
        for objective in self.objectives:
            objective.pressures_kpa = {
                channel: objective.pressures_kpa.get(
                    channel,
                    0.0,
                )
                for channel in sorted(members)
            }
            if objective.is_workspace:
                objective.workspace_channels = select_workspace_channels(
                    members,
                    objective.workspace_channels,
                    len(GOALS[objective.kind][1]),
                )

    def values(self) -> list[QuickstartObjective]:
        """Return values.

        Returns:
            list[QuickstartObjective]: Values.
        """
        return [self.copy(objective) for objective in self.objectives]
