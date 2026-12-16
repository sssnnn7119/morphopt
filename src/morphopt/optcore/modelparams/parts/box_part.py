"""Structured primitive Parts used by numerical optimization models."""

from __future__ import annotations

import math

import numpy as np
import torchfea

from ....constants import CONSTANT
from .fixed_part import FixedPart


def _positive(**values: float) -> None:
    """Validate that every named geometric dimension is finite and strictly positive.

    Args:
        **values: Additional keyword arguments accepted by the shared interface.

    Returns:
        None.
    """
    for name, value in values.items():
        if not math.isfinite(value) or value <= 0:
            raise ValueError(f"{name} must be finite and positive.")


class BoxPart(FixedPart):
    """Structured hexahedral box with node and surface sets for each face."""

    def __init__(
        self,
        length: float = CONSTANT.UI.SCHEMA_FIELDS.PARTS.BOXPART.LENGTH.DEFAULT,
        height: float = CONSTANT.UI.SCHEMA_FIELDS.PARTS.BOXPART.HEIGHT.DEFAULT,
        depth: float = CONSTANT.UI.SCHEMA_FIELDS.PARTS.BOXPART.DEPTH.DEFAULT,
        mesh_size: float = CONSTANT.UI.SCHEMA_FIELDS.PARTS.BOXPART.MESH_SIZE.DEFAULT,
        mesh_order: int = CONSTANT.UI.SCHEMA_FIELDS.PARTS.BOXPART.MESH_ORDER.DEFAULT,
        **kwargs,
    ) -> None:
        """Set the box dimensions, target spacing and interpolation order.

        Args:
            length (float): Axial or geometric length in model length units.
            height (float): Geometric height in model length units.
            depth (float): Box extent along the z-axis in model length units.
            mesh_size (float): Target finite-element edge length in model length units.
            mesh_order (int): Finite-element interpolation order: 1 for linear, 2 for quadratic
                elements.
            **kwargs: Additional keyword arguments accepted by the shared interface.

        Returns:
            None.
        """
        super().__init__(**kwargs)
        _positive(length=length, height=height, depth=depth, mesh_size=mesh_size)
        if mesh_order not in (1, 2):
            raise ValueError("mesh_order must be 1 or 2.")
        self.length, self.height, self.depth = length, height, depth
        self.mesh_size, self.mesh_order = mesh_size, mesh_order

    def _mesh_cache_key(self) -> object:
        """Identify the box dimensions and meshing settings that determine its cached mesh.

        Returns:
            tuple: Dimensions, target size, interpolation order, and exterior selection name.
        """
        return (
            self.length,
            self.height,
            self.depth,
            self.mesh_size,
            self.mesh_order,
            self.exterior_surface,
        )

    def build_part(self, path_result=None, pools=None) -> torchfea.part.PartDefinition:
        """Generate a structured hexahedral mesh with named node and face sets.

        Args:
            path_result: Optimization result directory containing scripts and log subdirectories.
            pools: Optional multiprocessing pool for geometry preparation or export.

        Returns:
            torchfea.part.PartDefinition: Box mesh with a C3D8 block and six face selections.
        """
        dimensions = [self.length, self.height, self.depth]
        axes = [
            np.linspace(0.0, size, max(2, math.ceil(size / self.mesh_size)) + 1)
            for size in dimensions
        ]
        nodes = np.stack(np.meshgrid(*axes, indexing="ij"), axis=-1).reshape(-1, 3)
        ids = np.arange(len(nodes)).reshape(*(len(axis) for axis in axes))
        offsets = [
            (0, 0, 0),
            (1, 0, 0),
            (1, 1, 0),
            (0, 1, 0),
            (0, 0, 1),
            (1, 0, 1),
            (1, 1, 1),
            (0, 1, 1),
        ]
        cells = np.stack(
            [
                ids[
                    a : len(axes[0]) - 1 + a,
                    b : len(axes[1]) - 1 + b,
                    c : len(axes[2]) - 1 + c,
                ].ravel()
                for a, b, c in offsets
            ],
            axis=1,
        )
        part = torchfea.part.PartDefinition(
            torchfea.part.PartParameters(nodes), order=self.mesh_order
        )
        part.add_element(torchfea.elements.C3D8Definition(cells), "C3D8")
        node_coordinates = nodes
        bounds = np.array(
            [[0.0, self.length], [0.0, self.height], [0.0, self.depth]],
            dtype=float,
        )
        part.add_node_set(np.arange(len(nodes)), "all")
        # TorchFEA local face indices in the C3D8 connectivity above.
        face_numbers = ((5, 3), (2, 4), (0, 1))
        exterior = torchfea.surface.SurfaceDefinition()
        for axis, label in enumerate("xyz"):
            for end, suffix in enumerate(("min", "max")):
                mask = np.isclose(node_coordinates[:, axis], bounds[axis, end])
                part.add_node_set(np.flatnonzero(mask), f"nodes_{label}{suffix}")
                rows = np.flatnonzero(mask[cells[:, 0 if end == 0 else 6]])
                side = face_numbers[axis][end]
                surface = torchfea.surface.SurfaceDefinition()
                surface.add_group("C3D8", rows, side)
                exterior.add_group("C3D8", rows, side)
                part.add_surface(surface, f"surface_{label}{suffix}")
        part.exterior_surface = self.exterior_surface or "extern"
        if part.exterior_surface in part.surfaces:
            raise ValueError(
                f"exterior_surface {part.exterior_surface!r} conflicts with a box face set."
            )
        part.add_surface(exterior, part.exterior_surface)
        return part
