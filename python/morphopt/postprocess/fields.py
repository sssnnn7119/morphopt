"""Finite-element fields, record tables, and nodal contour projections.

FiniteElementResults owns the numerical context for one model/solution pair.
Field providers and contour descriptors declare quantities; this module does
not load archives, write files, or choose UI labels.
"""

from __future__ import annotations

from collections.abc import Callable, Iterable, Iterator, Sequence
from dataclasses import dataclass
from enum import Enum
from functools import cached_property
from typing import Any

import numpy as np
import torch

from ._runtime import evaluation_defaults


def _as_array(value: torch.Tensor | np.ndarray) -> np.ndarray:
    """Convert numerical result data to a detached CPU NumPy view or array.

    Args:
        value (torch.Tensor | np.ndarray): Value assigned to or evaluated for the selected
            field.

    Returns:
        np.ndarray: CPU array containing the input values without an autograd graph.
    """
    return (
        value.detach().cpu().numpy()
        if isinstance(value, torch.Tensor)
        else np.asarray(value)
    )


class ResultLocation(str, Enum):
    """Identify the physical record location used by finite-element tables and exports."""

    NODES = "nodes"
    REFERENCE_POINTS = "reference_points"
    ELEMENTS = "elements"


@dataclass(frozen=True)
class ResultTable:
    """A field selection with stable columns and lazily evaluated rows."""

    name: str
    columns: tuple[str, ...]
    rows: Iterable[tuple]
    fields: tuple[str, ...] = ()


@dataclass(frozen=True)
class ContourField:
    """A displayed scalar component of a physical result field."""

    key: str
    source: str
    component: int


_NODE_KEYS = ("instance", "node_id")
_REFERENCE_POINT_KEYS = ("reference_point_id", "reference_point")
_ELEMENT_KEYS = ("instance", "element_block", "element_id", "integration_point")


_GAUSS_COMPONENTS = ((0, 0), (1, 1), (2, 2), (0, 1), (0, 2), (1, 2))
_GAUSS_COLUMNS = {
    "gauss_coordinates": ("X", "Y", "Z"),
    "energy": ("strain_energy_density", "reference_volume", "strain_energy"),
    "stress": ("S11", "S22", "S33", "S12", "S13", "S23", "S_Mises"),
    "strain": ("E11", "E22", "E33", "E12", "E13", "E23"),
}


CONTOUR_FIELDS = (
    ContourField("U", "displacement", 3),
    *(ContourField(f"U{axis}", "displacement", axis - 1) for axis in (1, 2, 3)),
    ContourField("S_Mises", "stress", 6),
    *(
        ContourField(key, "stress", index)
        for index, key in enumerate(_GAUSS_COLUMNS["stress"][:-1])
    ),
    *(
        ContourField(key, "strain", index)
        for index, key in enumerate(_GAUSS_COLUMNS["strain"])
    ),
    ContourField("strain_energy_density", "energy", 0),
)


def _record_keys(location: ResultLocation) -> tuple[str, ...]:
    """Select the identifying columns for a physical-field record location.

    Args:
        location (ResultLocation): Result record location: nodes, elements, reference points, or
            integration points.

    Returns:
        tuple[str, ...]: Node, reference-point, or element record keys in table-column order.
    """
    return {
        ResultLocation.NODES: _NODE_KEYS,
        ResultLocation.REFERENCE_POINTS: _REFERENCE_POINT_KEYS,
        ResultLocation.ELEMENTS: _ELEMENT_KEYS,
    }[location]


@dataclass(frozen=True)
class ResultField:
    """Physical field provider independent of display labels and file formats."""

    key: str
    description: str
    location: ResultLocation
    extract: Callable[[FiniteElementResults], ResultTable]
    gauss_kind: str | None = None

    def available(self, context: FiniteElementResults) -> bool:
        """Check whether the saved model supports this field at its record location.

        Args:
            context (FiniteElementResults): Finite-element result context providing the model,
                solution, and cached field evaluations.

        Returns:
            bool: True when the required reference points or integration-point element capabilities
                are available.
        """
        if self.location is ResultLocation.REFERENCE_POINTS:
            return next(context.reference_points(), None) is not None
        return (
            self.gauss_kind is None
            or next(context.gauss_blocks(self.gauss_kind), None) is not None
        )


class FiniteElementResults:
    """Evaluate fields and cache contour projections for one model and solution."""

    def __init__(self, controller: Any, result: Any) -> None:
        """Initialize FiniteElementResults and its configuration state.

        Args:
            controller (Any): Controller providing the current model and execution state.
            result (Any): Finite-element solution or completed operation result.

        Returns:
            None.
        """
        self.controller, self.result = controller, result
        self.assembly = controller.assembly
        self.assembly.prepare()
        self.assembly.apply(None, result.work_condition)
        self._contour_groups: dict[str, dict[str, np.ndarray]] = {}

    def available_fields(self, location: ResultLocation | str) -> tuple[str, ...]:
        """List supported table fields at one record location.

        Args:
            location (ResultLocation | str): Result record location: nodes, elements, reference
                points, or integration points.

        Returns:
            tuple[str, ...]: List supported table fields at one record location.
        """
        location = ResultLocation(location)
        with evaluation_defaults(self.result):
            return tuple(
                key
                for key, field in RESULT_FIELDS.items()
                if field.location is location and field.available(self)
            )

    def table(
        self,
        location: ResultLocation | str = ResultLocation.NODES,
        fields: Sequence[str] | None = None,
    ) -> ResultTable:
        """Join selected physical quantities onto stable record identifiers.

        Rows are evaluated lazily under the solution's Torch defaults. Fields unavailable for the
        model are omitted; an empty selection is rejected.

        Args:
            location (ResultLocation | str): Result record location: nodes, elements, reference
                points, or integration points.
            fields (Sequence[str] | None): Requested field keys; None selects the available defaults
                for the record location.

        Returns:
            ResultTable: Join selected physical quantities onto stable record identifiers.
        """
        location = ResultLocation(location)
        keys = (
            tuple(dict.fromkeys(fields))
            if fields is not None
            else self.available_fields(location)
        )
        if not keys:
            raise ValueError("Choose at least one result field.")
        providers = tuple(RESULT_FIELDS[key] for key in keys)
        if any(provider.location is not location for provider in providers):
            raise ValueError("Choose fields from one result location only.")
        with evaluation_defaults(self.result):
            providers = tuple(field for field in providers if field.available(self))
            if not providers:
                raise ValueError(
                    "The selected model has no data for these physical quantities."
                )
            return self._combined_table(location, providers)

    @cached_property
    def contour_fields(self) -> tuple[ContourField, ...]:
        """List supported contour choices for the current model and solution.

        Returns:
            tuple: Registered contour descriptors whose physical source is available on the model.
        """
        with evaluation_defaults(self.result), torch.no_grad():
            supported = {"displacement"}
            for kind in ("stress", "strain", "energy"):
                if next(self.gauss_blocks(kind), None) is not None:
                    supported.add(kind)
        return tuple(field for field in CONTOUR_FIELDS if field.source in supported)

    def contour_values(self, field: ContourField) -> dict[str, np.ndarray]:
        """Return a scalar node array for each supported instance.

        Args:
            field (ContourField): Field descriptor or result-field selection being evaluated.

        Returns:
            dict[str, np.ndarray]: A scalar node array for each supported instance.
        """
        if field.source not in self._contour_groups:
            with evaluation_defaults(self.result), torch.no_grad():
                self._contour_groups[field.source] = self._evaluate_contours(
                    field.source
                )
        return {
            name: values[:, field.component]
            for name, values in self._contour_groups[field.source].items()
        }

    @cached_property
    def coordinates(self) -> torch.Tensor:
        """Expand the saved generalized coordinates to the assembly result coordinates.

        Returns:
            torch.Tensor: Reduced generalized coordinate vector containing nodal translations and
                reference-point degrees of freedom.
        """
        with evaluation_defaults(self.result):
            return self.assembly.gc_to_rgc(self.result.gc.to(self.assembly.device))

    def instances(self) -> Iterator[tuple[str, Any, torch.Tensor]]:
        """Iterate instance translations in assembly coordinates.

        Returns:
            Iterator[tuple[str, Any, torch.Tensor]]: Instance name, runtime and nodal
                translations of shape (N, 3).
        """
        for name in self.controller.definition.instances:
            start, end = self.assembly.get_rgc_slice(name)
            yield (
                name,
                self.assembly.get_instance(name),
                self.coordinates[start:end].reshape(-1, 3),
            )

    def reference_points(self) -> Iterator[tuple[int, str, Any, np.ndarray]]:
        """Iterate reference-point displacements and rotations.

        Returns:
            Iterator[tuple[int, str, Any, np.ndarray]]: One-based index, name, runtime and
                six motion components.
        """
        for index, name in enumerate(
            sorted(self.controller.definition.reference_points), start=1
        ):
            start, end = self.assembly.get_rgc_slice(name)
            yield (
                index,
                name,
                self.assembly.get_reference_point(name),
                _as_array(self.coordinates[start:end]),
            )

    def element_blocks(self) -> Iterator[tuple[str, Any, str, Any, torch.Tensor]]:
        """Iterate solid element blocks with local nodal translations.

        Returns:
            Iterator[tuple[str, Any, str, Any, torch.Tensor]]: Instance name and runtime,
                block name and runtime, and local displacement.
        """
        for name, instance, displacement in self.instances():
            local = displacement @ instance.get_rotation_matrix()
            part = self.controller.definition.instances[name].part_name
            for block in self.controller.definition.parts[part].elements:
                element = self.assembly.get_part(part).get_element(block)
                if element.get_num_elements():
                    yield name, instance, block, element, local

    def connectivity(self, name: str, block: str):
        """Read the connectivity after native quadratic promotion.

        Args:
            name (str): Instance name.
            block (str): Element block in the referenced part.

        Returns:
            torch.Tensor: Zero-based node indices in local element order.
        """
        part = self.controller.definition.instances[name].part_name
        return (
            self.controller.assembly.get_part(part).get_element(block).definition.elems
        )

    @cached_property
    def gauss_positions(self) -> dict[tuple[str, str], np.ndarray]:
        """Transform integration points from part coordinates to assembly coordinates.

        Returns:
            dict[tuple[str, str], np.ndarray]: Coordinates by instance and block with shape
                (elements, points, 3).
        """
        positions = {}
        for name, instance, block, element, _ in self.element_blocks():
            getter = getattr(element, "get_gaussian_points", None)
            if getter is None:
                continue
            try:
                points = getter()
            except NotImplementedError:
                continue
            if points is None or not points.numel():
                continue
            points = points @ instance.get_rotation_matrix().T
            positions[name, block] = _as_array(points + instance.get_translation())
        return positions

    def gauss_blocks(
        self, kind: str
    ) -> Iterator[tuple[str, Any, str, Any, torch.Tensor]]:
        """Iterate element blocks supporting the requested integration-point quantity.

        Args:
            kind (str): Registered category or provider identifier used to dispatch the operation.

        Yields:
            tuple: Enabled element-block records with integration-point coordinates and the required physical evaluation methods.
        """
        required = {
            "gauss_coordinates": (),
            "energy": ("get_strain_energy_density", "get_weights"),
            "stress": ("get_deformation_gradient", "get_first_piola_stress"),
            "strain": ("get_deformation_gradient",),
        }[kind]
        for item in self.element_blocks():
            name, _, block, element, _ = item
            if (name, block) in self.gauss_positions and all(
                hasattr(element, attr) for attr in required
            ):
                yield item

    def gauss_values(self, kind: str) -> Iterator[tuple[str, str, Any, np.ndarray]]:
        """Yield block arrays (element, Gauss point, component) for export and display.

        Args:
            kind (str): Registered category or provider identifier used to dispatch the operation.

        Returns:
            Iterator[tuple[str, str, Any, np.ndarray]]: Instance name, block name, element runtime
                and field array for each block.
        """
        for name, instance, block, element, local in self.gauss_blocks(kind):
            with evaluation_defaults(self.result):
                positions = self.gauss_positions[name, block]
                if kind == "gauss_coordinates":
                    values = positions
                elif kind == "energy":
                    energy = element.get_strain_energy_density(local)
                    volume = element.get_weights()
                    if volume.ndim == 1:
                        volume = volume[:, None].expand_as(energy)
                    values = torch.stack((energy, volume, energy * volume), dim=-1)
                else:
                    gradient = element.get_deformation_gradient(local)
                    if kind == "strain":
                        identity = torch.eye(
                            3, dtype=gradient.dtype, device=gradient.device
                        )
                        tensor = (
                            gradient.transpose(-1, -2) @ gradient - identity
                        ) * 0.5
                    else:
                        jacobian = gradient.det()
                        if torch.any(jacobian <= 0):
                            raise ValueError(
                                "Cannot export Cauchy stress for an inverted element."
                            )
                        piola = element.get_first_piola_stress(local)
                        tensor = (piola @ gradient.transpose(-1, -2)) / jacobian[
                            ..., None, None
                        ]
                        tensor = (tensor + tensor.transpose(-1, -2)) * 0.5
                    rotation = instance.get_rotation_matrix()
                    tensor = rotation @ tensor @ rotation.T
                    values = torch.stack(
                        tuple(tensor[..., a, b] for a, b in _GAUSS_COMPONENTS), dim=-1
                    )
                    if kind == "stress":
                        identity = torch.eye(
                            3, dtype=tensor.dtype, device=tensor.device
                        )
                        trace = tensor.diagonal(dim1=-2, dim2=-1).sum(-1)
                        deviator = tensor - trace[..., None, None] * identity / 3
                        mises = (
                            (1.5 * deviator.square().sum((-1, -2))).clamp_min(0).sqrt()
                        )
                        values = torch.cat((values, mises[..., None]), dim=-1)
                values = _as_array(values)
            yield name, block, element, values

    def _evaluate_contours(self, source: str) -> dict[str, np.ndarray]:
        """Evaluate contours.

        Args:
            source (str): Source object, path, or metadata from which the operation reads its input.

        Returns:
            dict[str, np.ndarray]: Computed contour arrays keyed by physical field name.
        """
        if source == "displacement":
            values = {}
            for name, _instance, displacement in self.instances():
                components = _as_array(displacement)
                values[name] = np.column_stack(
                    (components, np.linalg.norm(components, axis=1))
                )
            return values

        columns = len(_GAUSS_COLUMNS[source])
        sums: dict[str, np.ndarray] = {}
        counts: dict[str, np.ndarray] = {}
        for name, block, element, values in self.gauss_values(source):
            if name not in sums:
                nodes = len(self.assembly.get_instance(name).nodes)
                sums[name] = np.zeros((nodes, columns))
                counts[name] = np.zeros((nodes, 1))
            weights = _as_array(element.get_weights())
            if weights.ndim == 1:
                weights = weights[:, None]
            weights = np.broadcast_to(weights, values.shape[:2])
            volumes = weights.sum(axis=1)
            means = np.full((values.shape[0], values.shape[2]), np.nan)
            np.divide(
                (values * weights[..., None]).sum(axis=1),
                volumes[:, None],
                out=means,
                where=volumes[:, None] > 0,
            )
            nodes = _as_array(self.connectivity(name, block)).astype(np.intp)
            valid = np.isfinite(means).all(axis=1)
            np.add.at(
                sums[name],
                nodes[valid].ravel(),
                np.repeat(means[valid], nodes.shape[1], axis=0),
            )
            np.add.at(counts[name], nodes[valid].ravel(), 1)
        return {
            name: np.divide(
                values,
                counts[name],
                out=np.full_like(values, np.nan),
                where=counts[name] > 0,
            )
            for name, values in sums.items()
        }

    def _record_rows(self, location: ResultLocation) -> Iterator[tuple]:
        """Generate identifying column values for each exported record.

        Args:
            location (ResultLocation): Result record location: nodes, elements, reference points, or
                integration points.

        Yields:
            tuple: Node, reference-point, or element/integration-point identifiers using one-based exported indices.
        """
        if location is ResultLocation.NODES:
            for name, instance, _ in self.instances():
                for index in range(len(instance.nodes)):
                    yield name, index + 1
        elif location is ResultLocation.REFERENCE_POINTS:
            for index, name, _point, _values in self.reference_points():
                yield index, name
        else:
            for name, _, block, element, _ in self.element_blocks():
                points = self.gauss_positions.get((name, block))
                for element_id in range(element.get_num_elements()):
                    if points is None:
                        yield name, block, int(element_id) + 1, None
                    else:
                        for point in range(points.shape[1]):
                            yield name, block, int(element_id) + 1, point + 1

    def _nodal_table(self, kind: str) -> ResultTable:
        """Build a lazy table of one nodal coordinate or displacement field.

        Args:
            kind (str): Registered category or provider identifier used to dispatch the operation.

        Returns:
            ResultTable: Identifying columns and the requested Cartesian values, with one row per
                enabled node.
        """
        columns = {
            "coordinates": ("X", "Y", "Z"),
            "displacement": ("U1", "U2", "U3", "U"),
            "deformed_coordinates": ("x", "y", "z"),
        }[kind]

        def rows() -> Iterator[tuple]:
            for name, instance, displacement in self.instances():
                position, value = _as_array(instance.nodes), _as_array(displacement)
                if kind == "coordinates":
                    data = position
                elif kind == "deformed_coordinates":
                    data = position + value
                else:
                    data = np.column_stack((value, np.linalg.norm(value, axis=1)))
                for index, row in enumerate(data, start=1):
                    yield name, index, *row

        return ResultTable(kind, (*_NODE_KEYS, *columns), rows())

    def _element_coordinate_table(self) -> ResultTable:
        """Build a table of reference element-centroid coordinates.

        Returns:
            ResultTable: Element identifiers and CX, CY, CZ; rows are repeated for each integration
                point when supported.
        """

        def rows() -> Iterator[tuple]:
            """Repeat each element centroid for its integration points.

            Returns:
                Iterator[tuple]: Instance, block, element and point identifiers followed by CX, CY and CZ.
            """
            for name, instance, block, element, _ in self.element_blocks():
                centers = _as_array(
                    instance.nodes[self.connectivity(name, block)].mean(dim=1)
                )
                points = self.gauss_positions.get((name, block))
                for index, element_id in enumerate(range(element.get_num_elements())):
                    for point in (
                        range(points.shape[1]) if points is not None else (None,)
                    ):
                        yield (
                            name,
                            block,
                            int(element_id) + 1,
                            point + 1 if point is not None else None,
                            *centers[index],
                        )

        return ResultTable(
            "element_coordinates", (*_ELEMENT_KEYS, "CX", "CY", "CZ"), rows()
        )

    def _reference_point_table(self, kind: str) -> ResultTable:
        """Build a lazy table of reference-point coordinates, translations, or rotations.

        Args:
            kind (str): Registered category or provider identifier used to dispatch the operation.

        Returns:
            ResultTable: One row per enabled reference point with identifiers and the requested
                components.
        """
        columns = {
            "coordinates": ("X", "Y", "Z"),
            "displacement": ("U1", "U2", "U3", "U"),
            "rotation": ("UR1", "UR2", "UR3", "UR"),
            "deformed_coordinates": ("x", "y", "z"),
        }[kind]

        def rows() -> Iterator[tuple]:
            """Stream the selected field for each reference point.

            Returns:
                Iterator[tuple]: Point index, name and the requested coordinates or motion components.
            """
            for index, name, point, values in self.reference_points():
                position = _as_array(point.get_node()).reshape(-1)
                if kind == "coordinates":
                    data = position
                elif kind == "deformed_coordinates":
                    data = position + values[:3]
                else:
                    components = values[:3] if kind == "displacement" else values[3:6]
                    data = (*components, np.linalg.norm(components))
                yield index, name, *data

        return ResultTable("rp_" + kind, (*_REFERENCE_POINT_KEYS, *columns), rows())

    def _gauss_table(self, kind: str) -> ResultTable:
        """Build a lazy table of integration-point physical values.

        Args:
            kind (str): Registered category or provider identifier used to dispatch the operation.

        Returns:
            ResultTable: Instance, element, and integration-point identifiers followed by the
                requested physical components.
        """

        def rows() -> Iterator[tuple]:
            """Stream field components in element and integration-point order.

            Returns:
                Iterator[tuple]: Instance, block, one-based element and point IDs, and field components.
            """
            for name, block, element, values in self.gauss_values(kind):
                element_ids = range(element.get_num_elements())
                for element_index, element_id in enumerate(element_ids):
                    for point in range(values.shape[1]):
                        yield (
                            name,
                            block,
                            int(element_id) + 1,
                            point + 1,
                            *values[element_index, point],
                        )

        return ResultTable(
            "gauss_" + kind, (*_ELEMENT_KEYS, *_GAUSS_COLUMNS[kind]), rows()
        )

    def _combined_table(
        self,
        location: ResultLocation,
        providers: tuple[ResultField, ...],
    ) -> ResultTable:
        """Join provider columns onto stable record IDs without materializing the full table.

        Args:
            location (ResultLocation): Result record location: nodes, elements, reference points, or
                integration points.
            providers (tuple[ResultField, ...]): Physical-field providers joined by the result-table
                operation.

        Returns:
            ResultTable: Join provider columns onto stable record IDs without materializing the full
                table.
        """
        keys = _record_keys(location)
        # Omit the integration-point identifier completely when no block has Gauss points.
        include_gauss = location is ResultLocation.ELEMENTS and bool(
            self.gauss_positions
        )
        output_keys = (
            keys[:-1]
            if location is ResultLocation.ELEMENTS and not include_gauss
            else keys
        )
        tables = tuple(provider.extract(self) for provider in providers)
        for table in tables:
            if table.columns[: len(keys)] != keys:
                raise ValueError(
                    f"Field {table.name} does not use the {location.value} record identifiers."
                )
        columns = (
            *output_keys,
            *(column for table in tables for column in table.columns[len(keys) :]),
        )
        if len(set(columns)) != len(columns):
            raise ValueError("Selected result fields contain duplicate column names.")

        def rows() -> Iterator[tuple]:
            records = iter(self._record_rows(location))
            with evaluation_defaults(self.result):
                iterators = [iter(table.rows) for table in tables]
                pending = [next(iterator, None) for iterator in iterators]
            while True:
                with evaluation_defaults(self.result):
                    record = next(records, None)
                    if record is None:
                        break
                    values = list(record[: len(output_keys)])
                    for index, table in enumerate(tables):
                        row = pending[index]
                        if row is not None and tuple(row[: len(keys)]) == record:
                            values.extend(row[len(keys) :])
                            pending[index] = next(iterators[index], None)
                        else:
                            values.extend([None] * (len(table.columns) - len(keys)))
                yield tuple(values)
            if any(row is not None for row in pending):
                raise ValueError(
                    "A result field contains unknown or out-of-order record identifiers."
                )

        return ResultTable(
            location.value, columns, rows(), tuple(field.key for field in providers)
        )


# Adding a physical quantity requires only a provider for one record location.
RESULT_FIELDS: dict[str, ResultField] = {
    "coordinates": ResultField(
        "coordinates",
        "Global reference node coordinates.",
        ResultLocation.NODES,
        lambda context: context._nodal_table("coordinates"),
    ),
    "displacement": ResultField(
        "displacement",
        "Global nodal displacement components and magnitude.",
        ResultLocation.NODES,
        lambda context: context._nodal_table("displacement"),
    ),
    "deformed_coordinates": ResultField(
        "deformed_coordinates",
        "Global deformed node coordinates.",
        ResultLocation.NODES,
        lambda context: context._nodal_table("deformed_coordinates"),
    ),
    "rp_coordinates": ResultField(
        "rp_coordinates",
        "Global reference-point coordinates.",
        ResultLocation.REFERENCE_POINTS,
        lambda context: context._reference_point_table("coordinates"),
    ),
    "rp_displacement": ResultField(
        "rp_displacement",
        "Global reference-point translation components and magnitude.",
        ResultLocation.REFERENCE_POINTS,
        lambda context: context._reference_point_table("displacement"),
    ),
    "rp_rotation": ResultField(
        "rp_rotation",
        "Global reference-point rotation vector components and magnitude in radians "
        "(axis-angle, not Euler angles).",
        ResultLocation.REFERENCE_POINTS,
        lambda context: context._reference_point_table("rotation"),
    ),
    "rp_deformed_coordinates": ResultField(
        "rp_deformed_coordinates",
        "Global translated reference-point coordinates.",
        ResultLocation.REFERENCE_POINTS,
        lambda context: context._reference_point_table("deformed_coordinates"),
    ),
    "element_coordinates": ResultField(
        "element_coordinates",
        "Mean global reference coordinates of an element's nodes.",
        ResultLocation.ELEMENTS,
        lambda context: context._element_coordinate_table(),
    ),
    "gauss_coordinates": ResultField(
        "gauss_coordinates",
        "Global reference integration-point coordinates.",
        ResultLocation.ELEMENTS,
        lambda context: context._gauss_table("gauss_coordinates"),
        "gauss_coordinates",
    ),
    "energy": ResultField(
        "energy",
        "Strain energy per reference volume, reference integration volume and their product.",
        ResultLocation.ELEMENTS,
        lambda context: context._gauss_table("energy"),
        "energy",
    ),
    "stress": ResultField(
        "stress",
        "Cauchy stress in global axes, evaluated separately at each integration point.",
        ResultLocation.ELEMENTS,
        lambda context: context._gauss_table("stress"),
        "stress",
    ),
    "strain": ResultField(
        "strain",
        "Green-Lagrange tensor strain in global reference axes; shear components are tensor shear.",
        ResultLocation.ELEMENTS,
        lambda context: context._gauss_table("strain"),
        "strain",
    ),
}
