"""Model-backed field selection and choices, independent of Qt widgets."""

from __future__ import annotations

from collections.abc import Sequence
from dataclasses import replace
from numbers import Real

from ...constants import CONSTANT
from ..model.fields import FieldSpec
from ..model.material_models import MATERIAL_MODEL_PARAMETERS
from ..model.node_types.parts import INPPartNode
from ..model.problem import (
    CADOperationNode,
    FEAComponentNode,
    LoadCaseNode,
    MaterialNode,
    Node,
    ProblemDefinition,
    SurfaceNode,
)
from .part_sets import PartSetCatalog


def penalty_targets(
    problem: ProblemDefinition, component: FEAComponentNode
) -> dict[str, str]:
    """Named assembly objects, filtered by the penalty's selected object category.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        component (FEAComponentNode): Model, result, or interface component processed by the
            operation.

    Returns:
        dict[str, str]: Named assembly objects, filtered by the penalty's selected object
            category.
    """
    targets = {name: "instance" for name in problem.instance_names()}
    targets.update(
        {
            node.name: "rp"
            for node in problem.fea_components()
            if node.type == "ReferencePoint"
        }
    )
    return {
        name: kind
        for name, kind in targets.items()
        if component.obj_type == "auto" or kind == component.obj_type
    }


def joint_parameter_issue(load_class: str, values: Sequence[object]) -> str | None:
    """Check joint-specific restrictions on known scalar values in TorchFEA order."""
    if load_class in {"SphericalJoint", "SingleDoFJoint"}:
        if isinstance(values[0], Real) and values[0] <= 0:
            return "joint_stiffness"
        if load_class == "SingleDoFJoint" and all(value == 0 for value in values[4:]):
            return "joint_direction"
    return None


def load_value_fields(load_class: str) -> tuple[FieldSpec, ...]:
    """Use the same scalar names for definitions and independent FE analyses.

    Args:
        load_class (str): Kernel load-interface class used to determine parameter names and
            defaults.

    Returns:
        tuple[FieldSpec, ...]: Use the same scalar names for definitions and independent FE
            analyses.
    """
    from ..model.registry import LOAD_TYPES

    return next(
        (
            node.value_fields
            for node in LOAD_TYPES.values()
            if node.load_class == load_class
        ),
        (),
    )


def fields_for_node(
    node: Node,
    problem: ProblemDefinition | None = None,
    *,
    sets: PartSetCatalog | None = None,
) -> tuple[list[FieldSpec], dict]:
    """Return fields for node.

    Args:
        node (Node): Definition node being inspected or edited.
        problem (ProblemDefinition | None): Editable problem definition shared by the UI
            application services.
        sets (PartSetCatalog | None): Named mesh selections available on the selected Part.

    Returns:
        tuple[list[FieldSpec], dict]: Visible fields and their dynamic choices.
    """
    fields = [field for field in node.fields if not field.hidden]
    choices: dict[str, list[str]] = {}
    if isinstance(node, LoadCaseNode):
        from ..i18n import tr

        fields = [
            replace(field, key=key, label_key=f"{load.name} · {tr(field.label_key)}")
            for key, (load, field) in node.parameters().items()
        ]
    if isinstance(node, SurfaceNode):
        fields.insert(
            0,
            FieldSpec(
                "is_updatable",
                "ui.schema.fields.is_updatable.label",
                "bool",
                type(node).is_updatable,
                doc_key="ui.schema.fields.is_updatable.help",
                read_only=node.factory is None,
            ),
        )
    if isinstance(node, INPPartNode):
        choices["inp_part_name"] = list(PartSetCatalog.inp_parts(node.mesh_file))
        catalog = sets or (PartSetCatalog(problem) if problem is not None else None)
        part_sets = catalog.for_part(node) if catalog else PartSetCatalog.inp(node)
        choices["exterior_surface"] = list(part_sets.surfaces)
    elif isinstance(node, CADOperationNode) and problem is not None:
        owner = problem.owner_of_cad_operation(node)
        operations = owner.operations if owner is not None else []
        index = operations.index(node) if node in operations else 0
        prior = (
            owner.live_cad_operations(operations[:index]) if owner is not None else []
        )
        for key in ("object_id", "tool_id", "input_id"):
            if node.has_field(key):
                choices[key] = [operation.operation_id for operation in prior]
    elif isinstance(node, FEAComponentNode) and problem is not None:
        choices = dynamic_choices(problem, node.type, node, sets=sets)
        if node.type == "PenaltyDoF":
            scalar = next(field for field in fields if field.key == "s")
            fields = sorted(
                (field for field in fields if field.key != "s"),
                key=lambda field: field.key != "obj_type",
            )
            kind = penalty_targets(problem, node).get(node.obj_name)
            if kind == "rp":
                fields.append(
                    replace(
                        scalar,
                        type="combo",
                        editable=False,
                        label_key="ui.penalty.dof",
                        choices=tuple(
                            range(
                                CONSTANT.UI.SCHEMA_FIELDS.FEA_COMPONENTS.BOUNDARYCONDITIONRP.INDEX_DOF.SIZE
                            )
                        ),
                    )
                )
            elif kind == "instance":
                fields.extend(
                    (
                        FieldSpec(
                            "node_index",
                            "ui.penalty.node_index",
                            "int",
                            0,
                            minimum=0,
                            doc_key="ui.penalty.node_index_help",
                        ),
                        FieldSpec(
                            "direction",
                            "ui.penalty.direction",
                            "combo",
                            0,
                            choices=(0, 1, 2),
                            editable=False,
                        ),
                    )
                )
    elif isinstance(node, MaterialNode):
        model = node.material_model
        common = {
            "part_name",
            "material_model",
            "density",
            "elementname",
            "sensitivity",
        }
        if node.is_updatable:
            common |= {
                "simp_ratio_min",
                "bounding_box",
                "simp_field_resolution",
                "degree",
                "initial_ratio",
                "voidpenalfactor",
                "materialpenalty",
            }
            if model in ("NeoHookean", "NeoHookeanLnJ"):
                common |= {"mumax", "kappamax"}
                model_parameters = set()
            else:
                model_parameters = set(MATERIAL_MODEL_PARAMETERS[model])
        else:
            model_parameters = set(MATERIAL_MODEL_PARAMETERS[model])
        fields = [field for field in fields if field.key in common | model_parameters]
        if problem is not None:
            choices["part_name"] = problem.part_names()
            catalog = sets or PartSetCatalog(problem)
            choices["elementname"] = list(catalog.for_part(node.part).elements)
        else:
            # Element blocks belong to a Part; the empty default is not a
            # complete static choice catalog.
            fields = [
                replace(field, choices=()) if field.key == "elementname" else field
                for field in fields
            ]
    fields = [
        replace(
            field,
            choices=tuple(
                dict.fromkeys(
                    [
                        *([""] if field.default == "" else []),
                        *choices[field.key],
                    ]
                )
            ),
        )
        if field.key in choices
        else field
        for field in fields
    ]
    return fields, choices


def dynamic_choices(
    problem: ProblemDefinition,
    itype: str,
    component: FEAComponentNode,
    *,
    sets: PartSetCatalog | None = None,
) -> dict[str, list[str]]:
    """Resolve choices against the owning Part, including imported INP meshes.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        itype (str): Registered interface-type name used to dispatch construction or field
            choices.
        component (FEAComponentNode): Model, result, or interface component processed by the
            operation.
        sets (PartSetCatalog | None): Named mesh selections available on the selected Part.

    Returns:
        dict[str, list[str]]: Resolve choices against the owning Part, including imported INP
            meshes.
    """
    catalog = sets or PartSetCatalog(problem)
    references = {
        "set_nodes_name": (component.instance_name or "", "nodes"),
        "surface_name": (component.instance_name or "", "surfaces"),
        "surface_name1": (component.instance_name1 or "", "surfaces"),
        "surface_name2": (component.instance_name2 or "", "surfaces"),
        "element_name": (component.instance_name or "", "elements"),
    }
    rp_names = [
        node.name for node in problem.fea_components() if node.type == "ReferencePoint"
    ]
    choices: dict[str, list[str]] = {}
    for field in component.fields:
        key = field.key
        if key in ("instance_name", "instance_name1", "instance_name2"):
            choices[key] = problem.instance_names()
        elif key in references:
            name, kind = references[key]
            part_sets = catalog.for_instance(name)
            choices[key] = list(getattr(part_sets, kind))
        elif key in ("rp_name", "rp_name1", "rp_name2"):
            choices[key] = rp_names
        elif key == "obj_name" and itype == "PenaltyDoF":
            choices[key] = list(penalty_targets(problem, component))
    return choices


class SnippetInputs:
    """Model-backed snippet options and reference consistency policy."""

    editable = frozenset(
        {"instances", "reference_points", "elements", "force_loads", "moment_loads"}
    )

    def __init__(self, problem: ProblemDefinition):
        """Initialize SnippetInputs and its configuration state.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
        """
        self.problem = problem

    def values(self, source: str, *, instance_name: str = "") -> list:
        """Return values.

        Args:
            source (str): Source object, path, or metadata from which the operation reads its input.
            instance_name (str): Registered Instance name in the assembly.

        Returns:
            list: Values.
        """
        catalog = PartSetCatalog(self.problem)
        providers = {
            "load_steps": lambda: (
                list(self.problem.steps.step_values) if self.problem.steps else []
            ),
            "instances": self.problem.instance_names,
            "reference_points": self.problem.reference_point_names,
            "elements": lambda: list(catalog.for_instance(instance_name).elements),
            "force_loads": lambda: [
                node.name
                for node in self.problem.fea_components()
                if node.type == "ConcentratedForce" and node.name
            ],
            "moment_loads": lambda: [
                node.name
                for node in self.problem.fea_components()
                if node.type == "ConcentratedMoment" and node.name
            ],
            "axis": lambda: list(range(3)),
            "translation_axis": lambda: list(range(3)),
            "rotation_axis": lambda: list(range(3, 6)),
            "six_component": lambda: list(range(6)),
        }
        return providers[source]()

    def jacobian_issue(self, values: dict) -> str | None:
        """Return jacobian issue.

        Args:
            values (dict): Values aligned with the parameters or records processed by this
                interface.

        Returns:
            str | None: Jacobian issue.
        """
        components = {node.name: node for node in self.problem.fea_components()}
        reference = components.get(str(values.get("reference_point_name", "")).strip())
        force = components.get(str(values.get("force_load_name", "")).strip())
        moment = components.get(str(values.get("moment_load_name", "")).strip())
        if (
            reference is None
            or reference.type != "ReferencePoint"
            or force is None
            or force.type != "ConcentratedForce"
            or moment is None
            or moment.type != "ConcentratedMoment"
        ):
            return "ui.widgets.template_insert_dialog.the_jacobian_template_requires_a_reference_point_force_and_moment_that_a"
        if (
            force.reference_point is not reference
            or moment.reference_point is not reference
        ):
            return "ui.widgets.template_insert_dialog.the_concentrated_force_concentrated_moment_and_selected_reference_point"
        return None
