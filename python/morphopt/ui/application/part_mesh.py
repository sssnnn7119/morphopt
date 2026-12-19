"""Inspect the native part mesh without creating a complete optimization."""

from __future__ import annotations

import json
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

from ..._bindings import torchfea
from ...cli import _environment, _executable
from ..model.node_types.parts import BoundaryPartNode
from ..model.problem import InstanceNode, PartNode, ProblemDefinition, SurfaceNode


def symmetry_updates(problem: ProblemDefinition) -> list[dict]:
    """Extract the geometry inputs shared by preview and native meshing.

    Args:
        problem: Current editable task.

    Returns:
        Part names and their ordered symmetry and relation constraints.
    """
    if problem.updater is None:
        return []
    return [
        {"part_name": name, "symmetry_constraints": rules}
        for item in problem.updater.geometry
        if (rules := item.get("symmetry_constraints"))
        and (name := getattr(item.get("target"), "name", item.get("part_name")))
    ]


def boundary_placements(
    part: BoundaryPartNode, problem: ProblemDefinition
) -> list[tuple[SurfaceNode, list[InstanceNode]]]:
    """Resolve rigid copies for display while their volume mesh is still unavailable.

    Args:
        part: Selected boundary part.
        problem: Editable task owning the surface relationships.

    Returns:
        Source surface and ordered transforms for each boundary in the part.
    """
    parents = {}
    for update in symmetry_updates(problem):
        if update["part_name"] != part.name:
            continue
        for rule in update["symmetry_constraints"]:
            if rule["type"] not in ("CPGEORelation", "BspRelation"):
                continue
            source, target = (
                rule.get("surface_index"),
                rule.get("related_surface_index"),
            )
            if source is None or target is None:
                continue
            pose = rule["params"]["pose"]
            transform = InstanceNode(
                params={"translation": pose[:3], "rotation": pose[3:]}
            )
            parents[target] = source, transform
    placements = []
    for index in range(len(part.surfaces)):
        transforms = []
        while index in parents:
            if len(transforms) >= len(parents):
                raise ValueError("Cyclic surface relation")
            index, transform = parents[index]
            transforms.append(transform)
        placements.append((part.surfaces[index], transforms[::-1]))
    return placements


def mesh_request(node: PartNode, problem: ProblemDefinition) -> dict:
    """Collect only the inputs that affect the selected mesh.

    Args:
        node: Selected part definition.
        problem: Current editable task.

    Returns:
        Part subtree with its surface symmetries.
    """
    # Instance poses are applied by the viewer after local meshing.
    part = node.to_dict()
    part["children"] = [
        child for child in part["children"] if child["kind"] != "instance"
    ]
    return {
        "part": part,
        "geometry": [
            item for item in symmetry_updates(problem) if item["part_name"] == node.name
        ],
    }


def build_part_mesh(
    node: PartNode, problem: ProblemDefinition
) -> torchfea.part.PartDefinition:
    """Mesh a single part using the same parser and mesh builder as optimization.

    Args:
        node: Selected part including surface definitions or imported data.
        problem: Editable definition supplying the symmetry constraints.

    Returns:
        TorchFEA part in local coordinates, including named sets and element blocks.
    """
    request = mesh_request(node, problem)
    with TemporaryDirectory(prefix="morphopt-part-") as directory:
        source = Path(directory) / "part.json"
        model = Path(directory) / "part.tfea"
        source.write_text(json.dumps(request, ensure_ascii=False), encoding="utf-8")
        binary = _executable()
        result = subprocess.run(
            [binary, "mesh", source, model],
            env=_environment(binary),
            check=False,
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        if result.returncode:
            message = result.stderr.strip() or result.stdout.strip()
            raise ValueError(
                message.removeprefix(f"{source}: ") or f"Cannot mesh {node.name}"
            )
        return torchfea.load_model(model).definition.parts[node.name]
