"""Evaluated design and deformation meshes in a standard VTK multiblock time series."""

from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path
from xml.etree import ElementTree

import pyvista as pv


def snapshot_path(log_folder: str | Path, iteration: int) -> Path:
    """Locate the native multiblock file for a completed solve.

    Args:
        log_folder: Optimization log directory.
        iteration: One-based history row.

    Returns:
        Path to the VTM file for the selected iteration.
    """
    return Path(log_folder) / "views" / f"iteration_{iteration:06d}.vtm"


@dataclass
class SavedComponent:
    """Index of the native datasets for a component; reading the index loads no meshes."""

    category: str
    name: str
    class_name: str
    files: dict[str, Path]

    @property
    def export_modes(self) -> tuple[str, ...]:
        """Return the export choices supported by this native view."""
        if self.class_name == "BoundaryPart":
            return ("all_surfaces",)
        if self.class_name == "SIMP_BSPFieldMaterials":
            return ("density_field", "voxel_obj")
        return ()

    def mesh(self, key: str) -> pv.DataSet:
        """Load one saved dataset without reading the other layers.

        Args:
            key: Dataset name in this component's VTM block.

        Returns:
            The geometry, control net or material field for this layer.
        """
        return pv.read(self.files[key])


class Snapshot:
    """Index a VTM by block names so selecting one view reads only the required files."""

    def __init__(self, path: Path) -> None:
        """Index the component and load-case metadata for a single iteration.

        Args:
            path: VTM file containing the relative dataset paths.
        """
        self.components: dict[tuple[str, str], SavedComponent] = {}
        root = ElementTree.parse(path).getroot().find("vtkMultiBlockDataSet")
        displacement = root.find("Block[@name='Displacement']")
        if displacement is None:
            raise ValueError(f"Missing Displacement block in {path}")
        self._instances = self._files(displacement, path.parent)
        self._case_instances: dict[str, list[str]] = {}
        if self._instances:
            index = path.with_suffix("") / "load_cases.json"
            self._case_instances = json.loads(index.read_text(encoding="utf-8"))

        for group in root.findall("Block"):
            category = group.attrib["name"]
            for item in group.findall("Block"):
                name = item.attrib["name"]
                cls = item.find("Block")
                self.components[category, name] = SavedComponent(
                    category, name, cls.attrib["name"], self._files(cls, path.parent)
                )

    @property
    def cases(self) -> tuple[str, ...]:
        """Return the load cases in the solver's registration order."""
        return tuple(self._case_instances)

    def deformation_mesh(self, case: str) -> pv.PolyData | None:
        """Read only the requested displacement array on each participating instance.

        Args:
            case: Registered name of a load case in this snapshot.

        Returns:
            A deformed assembly with displacement vectors, or None for an absent case.
        """
        meshes = []
        field = f"U_{case}"
        for name in self._case_instances.get(case, ()):
            reader = pv.get_reader(self._instances[name])
            reader.disable_all_point_arrays()
            reader.enable_point_array(field)
            mesh = reader.read()
            u = mesh.point_data.pop(field)
            mesh.points = mesh.points + u
            mesh.point_data["U"] = u
            meshes.append(mesh)
        if not meshes:
            return None
        return meshes[0] if len(meshes) == 1 else pv.merge(meshes, merge_points=False)

    @staticmethod
    def _files(block, directory: Path) -> dict[str, Path]:
        return {
            node.attrib["name"]: directory / node.attrib["file"]
            for node in block.findall("DataSet")
            if "file" in node.attrib
        }
