"""Explicit symmetry node types and their editable fields."""

from __future__ import annotations

from typing import ClassVar

from ....constants import CONSTANT
from ..base_nodes import SurfaceConstraintNode
from ..fields import FieldSpec


class BspMirrorConstraintNode(SurfaceConstraintNode):
    """UI definition of BspMirrorConstraint."""

    type_name: ClassVar[str] = "BspMirror"
    backend_class: ClassVar[str] = "BspMirrorConstraint"
    label_key: ClassVar[str] = "ui.schema.catalog.symmetry_constraint.bspmirror.label"
    factory: ClassVar[str] = "BSP"
    method: ClassVar[str] = "mirror"
    Defaults = CONSTANT.UI.SCHEMA_FIELDS.SURFACE_CONSTRAINTS.BSPMIRROR
    plane: str
    offset: float | str
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "plane",
            "ui.schema.fields.plane.label.text",
            "combo",
            Defaults.PLANE.DEFAULT,
            doc_key="ui.schema.fields.plane.help.xz_y_0_xy_z_offset",
            choices=Defaults.PLANE.CHOICES,
        ),
        FieldSpec(
            "offset",
            "ui.schema.fields.offset.label.text",
            "float",
            Defaults.OFFSET.DEFAULT,
            doc_key="ui.schema.fields.offset.help.xy_xz_0",
        ),
    )


class BspRotationConstraintNode(SurfaceConstraintNode):
    """UI definition of BSP periodic rotation around the global Z axis."""

    type_name: ClassVar[str] = "BspRotation"
    backend_class: ClassVar[str] = "BspRotationalSymmetryConstraint"
    label_key: ClassVar[str] = "ui.schema.catalog.symmetry_constraint.bsprotation.label"
    factory: ClassVar[str] = "BSP"
    method: ClassVar[str] = "rotate"
    Defaults = CONSTANT.UI.SCHEMA_FIELDS.SURFACE_CONSTRAINTS.BSPROTATION
    order: int | str
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "order",
            "ui.schema.fields.order.label.text",
            "int",
            Defaults.ORDER.DEFAULT,
            minimum=Defaults.ORDER.MIN,
            doc_key="ui.schema.fields.order.help.bsp_rotation",
        ),
    )


class BspZMirrorConstraintNode(SurfaceConstraintNode):
    """BSP axial mirror with an automatically determined mid-plane."""

    type_name: ClassVar[str] = "BspZMirror"
    backend_class: ClassVar[str] = "BspZMirrorConstraint"
    label_key: ClassVar[str] = "ui.schema.catalog.symmetry_constraint.bspzmirror.label"
    factory: ClassVar[str] = "BSP"
    method: ClassVar[str] = "mirror_z"
    fields: ClassVar[tuple[FieldSpec, ...]] = ()


class BspZAntisymmetryConstraintNode(SurfaceConstraintNode):
    """BSP axial half-turn symmetry with reversed circumferential order."""

    type_name: ClassVar[str] = "BspZAntisymmetry"
    backend_class: ClassVar[str] = "BspZAntisymmetryConstraint"
    label_key: ClassVar[str] = "ui.schema.catalog.symmetry_constraint.bspzantisymmetry.label"
    factory: ClassVar[str] = "BSP"
    method: ClassVar[str] = "antisymmetry_z"
    fields: ClassVar[tuple[FieldSpec, ...]] = ()


class BspZPeriodicConstraintNode(SurfaceConstraintNode):
    """BSP axial translation periods outside the fixed end guards."""

    type_name: ClassVar[str] = "BspZPeriodic"
    backend_class: ClassVar[str] = "BspZPeriodicityConstraint"
    label_key: ClassVar[str] = "ui.schema.catalog.symmetry_constraint.bspzperiodic.label"
    factory: ClassVar[str] = "BSP"
    method: ClassVar[str] = "periodic_z"
    Defaults = CONSTANT.UI.SCHEMA_FIELDS.SURFACE_CONSTRAINTS.BSPZPERIODIC
    periods: int | str
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "periods", "ui.schema.fields.periods.label", "int",
            Defaults.PERIODS.DEFAULT, minimum=Defaults.PERIODS.MIN,
            doc_key="ui.schema.fields.periods.help.bsp_axial",
        ),
    )


_REPLICATE_PRIMARY = FieldSpec("replicate_primary", "ui.schema.fields.replicate_primary", "bool", True)


class CPGEOMirrorConstraintNode(SurfaceConstraintNode):
    """UI definition of CPGEOMirrorConstraint."""

    type_name: ClassVar[str] = "CPGEOMirror"
    backend_class: ClassVar[str] = "CPGEOMirrorConstraint"
    label_key: ClassVar[str] = "ui.schema.catalog.symmetry_constraint.cpgeomirror.label"
    factory: ClassVar[str] = "CPGEO"
    method: ClassVar[str] = "mirror"
    Defaults = CONSTANT.UI.SCHEMA_FIELDS.SURFACE_CONSTRAINTS.CPGEOMIRROR
    plane: str
    offset: float | str
    replicate_primary: bool
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "plane",
            "ui.schema.fields.plane.label.text",
            "combo",
            Defaults.PLANE.DEFAULT,
            doc_key="ui.schema.fields.plane.help.offset",
            choices=Defaults.PLANE.CHOICES,
        ),
        FieldSpec(
            "offset",
            "ui.schema.fields.offset.label.text",
            "float",
            Defaults.OFFSET.DEFAULT,
        ),
        _REPLICATE_PRIMARY,
    )


class CPGEORotationConstraintNode(SurfaceConstraintNode):
    """UI definition of CPGEORotationalSymmetryConstraint."""

    type_name: ClassVar[str] = "CPGEORotation"
    backend_class: ClassVar[str] = "CPGEORotationalSymmetryConstraint"
    label_key: ClassVar[str] = (
        "ui.schema.catalog.symmetry_constraint.cpgeorotation.label"
    )
    factory: ClassVar[str] = "CPGEO"
    method: ClassVar[str] = "rotate"
    Defaults = CONSTANT.UI.SCHEMA_FIELDS.SURFACE_CONSTRAINTS.CPGEOROTATION
    axis: str
    order: int | str
    center: list[float] | str
    replicate_primary: bool
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "axis",
            "ui.schema.fields.axis.label.text",
            "combo",
            Defaults.AXIS.DEFAULT,
            doc_key="ui.schema.fields.axis.help.text",
            choices=Defaults.AXIS.CHOICES,
        ),
        FieldSpec(
            "order",
            "ui.schema.fields.order.label.text",
            "int",
            Defaults.ORDER.DEFAULT,
            minimum=Defaults.ORDER.MIN,
        ),
        FieldSpec(
            "center",
            "ui.schema.fields.center.label.text",
            "vec3",
            Defaults.CENTER.DEFAULT,
            components=("ui.parameters.x", "ui.parameters.y", "ui.parameters.z"),
        ),
        _REPLICATE_PRIMARY,
    )


class BspRelationConstraintNode(SurfaceConstraintNode):
    """UI definition of BspSurfaceRelationConstraint."""

    type_name: ClassVar[str] = "BspRelation"
    backend_class: ClassVar[str] = "BspSurfaceRelationConstraint"
    label_key: ClassVar[str] = "ui.schema.catalog.symmetry_constraint.bsprelation.label"
    factory: ClassVar[str] = "BSP"
    method: ClassVar[str] = "relate"
    related_surface: ClassVar[bool] = True
    Defaults = CONSTANT.UI.SCHEMA_FIELDS.SURFACE_CONSTRAINTS.BSPRELATION
    pose: list[float] | str
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "pose",
            "ui.schema.fields.pose.label.tx_ty_tz_rx_ry_rz",
            "vec6",
            Defaults.POSE.DEFAULT,
            components=(
                "ui.parameters.tx", "ui.parameters.ty", "ui.parameters.tz",
                "ui.parameters.rx", "ui.parameters.ry", "ui.parameters.rz",
            ),
        ),
    )


class CPGEORelationConstraintNode(SurfaceConstraintNode):
    """UI definition of CPGEOSurfaceRelationConstraint."""

    type_name: ClassVar[str] = "CPGEORelation"
    backend_class: ClassVar[str] = "CPGEOSurfaceRelationConstraint"
    label_key: ClassVar[str] = (
        "ui.schema.catalog.symmetry_constraint.cpgeorelation.label"
    )
    factory: ClassVar[str] = "CPGEO"
    method: ClassVar[str] = "relate"
    related_surface: ClassVar[bool] = True
    Defaults = CONSTANT.UI.SCHEMA_FIELDS.SURFACE_CONSTRAINTS.CPGEORELATION
    pose: list[float] | str
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "pose",
            "ui.schema.fields.pose.label.tx_ty_tz_rx_ry_rz",
            "vec6",
            Defaults.POSE.DEFAULT,
            components=(
                "ui.parameters.tx", "ui.parameters.ty", "ui.parameters.tz",
                "ui.parameters.rx", "ui.parameters.ry", "ui.parameters.rz",
            ),
        ),
    )


class CustomSurfaceConstraintNode(SurfaceConstraintNode):
    """UI definition of Custom."""

    type_name: ClassVar[str] = "Custom"
    backend_class: ClassVar[str] = ""
    label_key: ClassVar[str] = "ui.schema.catalog.symmetry_constraint.custom.label"
    factory: ClassVar[str | None] = None
    method: ClassVar[str | None] = None
    Defaults = CONSTANT.UI.SCHEMA_FIELDS.SURFACE_CONSTRAINTS.CUSTOM
    code: str
    fields: ClassVar[tuple[FieldSpec, ...]] = (
        FieldSpec(
            "code",
            "ui.schema.fields.code.label.constraint_function_body",
            "code",
            Defaults.CODE.DEFAULT,
            doc_key="ui.schema.fields.code.help.custom_code_executed_by_apply_surface_constraints",
        ),
    )
