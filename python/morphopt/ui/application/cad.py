"""Translate ordered UI features to TorchFEA CAD operations."""

from __future__ import annotations

import base64
import json
from pathlib import Path

import numpy as np

from ..._bindings import cad
from ..model.node_types.cad import StepImportOperationNode
from ..model.node_types.parts import BoundaryPartNode, CADPartNode
from ..model.node_types.surfaces import MeshSurfaceNode
from ..model.problem import CADOperationNode, ProblemDefinition
from ..model.registry import CAD_OPERATION_TYPES
from .expressions import DefinitionValues


def cad_operation_from_node(
    operation: CADOperationNode, values: DefinitionValues | None = None
) -> cad.CADOperation:
    """Convert a feature to a TorchFEA operation, preserving references by ID.

    Args:
        operation: Primitive, transform, Boolean or embedded STEP feature.
        values: Numeric values resolved from the editable task.

    Returns:
        A TorchFEA CAD operation ready for insertion into a history.
    """
    kind = operation.operation_type
    if isinstance(operation, StepImportOperationNode):
        return cad.StepImport(
            base64.b64decode(operation.data, validate=True).decode("utf-8")
        )
    kwargs = {}
    for field in CAD_OPERATION_TYPES[kind].fields:
        value = operation.get_field(field.key)
        if values is not None and field.type == "float":
            value = values.resolve(value)
        kwargs[field.key] = value
    return getattr(cad, kind)(**kwargs)


def cad_preview_signature(
    node: CADPartNode, problem: ProblemDefinition | None = None
) -> tuple[str, ...]:
    """Identify the geometry and tessellation inputs for preview caching.

    Args:
        node: Ordered CAD feature tree.
        problem: Current task.

    Returns:
        Hashable CAD parameters, independent of the instance poses.
    """
    return (
        str(node.mesh_size),
        *(json.dumps(op.to_dict(), sort_keys=True) for op in node.operations),
    )


def cad_part_from_node(
    node: CADPartNode, problem: ProblemDefinition | None = None
) -> cad.CADHistory:
    """Build the ordered CAD definition used for preview, export and conversion.

    Args:
        node: CAD part and its ordered operations.
        problem: Current task.

    Returns:
        A TorchFEA history in the part coordinate system.
    """
    values = DefinitionValues(problem)
    history = cad.CADHistory(
        values.resolve(node.mesh_size), node.exterior_surface or "extern"
    )
    for op in node.operations:
        history.add_operation(cad_operation_from_node(op, values), op.operation_id)
    return history


def cad_brep_records_from_node(
    node: CADPartNode, problem: ProblemDefinition | None = None
) -> list[dict]:
    """Tessellate OCC faces and extract each visible boundary edge once.

    Args:
        node: CAD part to preview.
        problem: Current task.

    Returns:
        Display triangles in increasing Gmsh tag order, matching C++ face numbering.
    """
    if not node.operations:
        return []
    mesh = cad_part_from_node(node, problem).preview()
    points = mesh.nodes.numpy()
    triangles = mesh.triangles.numpy()
    tags = mesh.surface_tags.numpy()
    records = []
    for tag in np.unique(tags):
        cells = triangles[tags == tag]
        edges = np.concatenate([cells[:, [0, 1]], cells[:, [1, 2]], cells[:, [2, 0]]])
        lines, counts = np.unique(np.sort(edges, axis=1), axis=0, return_counts=True)
        records.append(
            {"points": points, "triangles": cells, "edges": lines[counts == 1]}
        )
    return records


def export_cad_step(
    node: CADPartNode, path: str | Path, problem: ProblemDefinition | None = None
) -> None:
    """Export the current solids in local coordinates without meshing.

    Args:
        node: Selected CAD part.
        path: STEP destination.
        problem: Current task.

    Returns:
        None.
    """
    cad_part_from_node(node, problem).export_step(path)


def convert_cad_to_boundary(
    node: CADPartNode,
    problem: ProblemDefinition,
    asset_directory: str | Path,
) -> BoundaryPartNode:
    """Convert the exterior and cavities into fixed STL boundaries.

    Args:
        node: CAD part to convert.
        problem: Current task.
        asset_directory: Directory in which to write the triangular shells.

    Returns:
        Boundary part with the solid exterior first, then its internal cavities.
    """
    import pyvista as pv

    history = cad_part_from_node(node, problem)
    mesh = history.preview()
    surface = pv.PolyData.from_regular_faces(
        mesh.nodes.numpy(), mesh.triangles.numpy()
    ).clean()
    shells = [
        block.extract_surface(algorithm="dataset_surface")
        for block in surface.split_bodies()
    ]
    if not shells or any(not shell.is_manifold for shell in shells):
        raise ValueError("CAD conversion requires closed shells.")
    shells.sort(key=lambda shell: shell.volume, reverse=True)
    for cavity in shells[1:]:
        inside = cavity.select_interior_points(shells[0], method="cell_locator")
        if not inside.point_data["selected_points"].all():
            raise ValueError(
                "A boundary part requires a single exterior containing all cavities."
            )
    directory = Path(asset_directory)
    directory.mkdir(parents=True, exist_ok=True)
    replacement = BoundaryPartNode(
        name=node.name,
        fea_seed_size=history.mesh_size,
        mesh_order=node.mesh_order,
        exterior_surface="surface_0_All",
    )
    for index, shell in enumerate(shells):
        path = directory / f"surface_{index}.stl"
        shell.save(path)
        replacement.add_surface(MeshSurfaceNode(name=path.stem, path_stl=str(path)))
    return replacement


def save_boundary_assets(part: BoundaryPartNode, directory: Path) -> None:
    """Keep converted STL assets after the worker directory is removed.

    Args:
        part: Replacement returned by the CAD conversion worker.
        directory: Destination selected by the user.

    Returns:
        None. Each path references a persistent file.
    """
    from hashlib import sha256

    from ...utils.paths import sanitize_name

    for surface in part.surfaces:
        data = Path(surface.path_stl).read_bytes()
        digest = sha256(data).hexdigest()[:16]
        target = directory / f"{sanitize_name(part.name)}_{surface.name}_{digest}.stl"
        if not target.exists():
            with target.open("xb") as output:
                output.write(data)
        elif target.read_bytes() != data:
            raise FileExistsError(target)
        surface.path_stl = str(target)
