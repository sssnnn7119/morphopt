"""Symmetry constraints for CPGEO control meshes."""

from __future__ import annotations

from abc import abstractmethod
from collections.abc import Sequence
from typing import TYPE_CHECKING

import cpgeo
import numpy as np

from .base_constraints import (
    BaseSurfaceConstraints,
    SurfaceRelationConstraint,
)

if TYPE_CHECKING:
    from .cpgeo_surface import CPGEOSurface


class _CPGEOSymmetryConstraint(BaseSurfaceConstraints["CPGEOSurface"]):
    """Apply CPGEO's symmetry correspondence to differentiable design coordinates."""

    def validate_surface(self, surface: CPGEOSurface) -> None:
        """Validate surface.

        Args:
            surface (CPGEOSurface): Surface interface to register, evaluate, or constrain.
        """
        from .cpgeo_surface import CPGEOSurface

        if not isinstance(surface, CPGEOSurface):
            raise TypeError("CPGEO symmetry constraints require a CPGEO surface.")


    def __init__(self) -> None:
        self._additional_symmetries: list[_CPGEOSymmetryConstraint] = []
        self._bound_model: cpgeo.CPGEO | None = None

    def add_generator(self, generator: _CPGEOSymmetryConstraint) -> None:
        """Include another symmetry when CPGEO next builds the shared control map."""
        self._additional_symmetries.append(generator)
        self._bound_model = None

    @abstractmethod
    def transform(self) -> np.ndarray:
        """Return the 3-by-4 affine transform for one application of this generator."""

    def reinitialize(self, surface: CPGEOSurface) -> None:
        """Construct the constrained native surface once all generators are registered."""
        if self._bound_model is surface.model:
            return
        generators = np.stack([g.transform() for g in (self, *self._additional_symmetries)])
        state = surface.model.snapshot()
        if not np.array_equal(state.generators, generators):
            surface.synchronize()
            state = surface.model.snapshot()
            surface.model = cpgeo.CPGEO(state.control_points, state.triangles, state.influence_count,
                                        generators=generators, seed_size=surface.init_size,
                                        fixed_control_indices=state.fixed_control_indices)
            state = surface.model.snapshot()
        surface.control_points = state.control_points
        surface._bind_native_controls(state)
        self._bound_model = surface.model
        surface.pre_load()
        surface.reconstructed = True

    def apply(self, surface: CPGEOSurface) -> None:
        """Project live tensor coordinates through the surface-owned constraints."""
        surface.set_surface_parameters(surface.control_points)


class CPGEOMirrorConstraint(_CPGEOSymmetryConstraint):
    """Mirror a CPGEO control mesh across a coordinate plane."""

    def __init__(self, plane: str = "yz", offset: float = 0.0) -> None:
        """Initialize CPGEOMirrorConstraint and its configuration state.

        Args:
            plane (str): Coordinate plane used for mirror symmetry. The positive side is retained.
            offset (float): Signed plane or surface offset in model length units.
        """
        super().__init__()
        self.plane = plane.lower()
        if self.plane not in {"xy", "xz", "yz"}:
            raise ValueError("plane must be one of 'xy', 'xz' or 'yz'.")
        self.offset = float(offset)

    def transform(self) -> np.ndarray:
        """Return the affine reflection about the offset mirror plane."""
        return cpgeo.symmetry_mirror(self.plane, offset=self.offset)


class CPGEORotationalSymmetryConstraint(_CPGEOSymmetryConstraint):
    """Apply finite rotational symmetry to a CPGEO control mesh."""

    def __init__(
        self,
        axis: str | Sequence[float] = "z",
        order: int = 2,
        center: Sequence[float] = (0.0, 0.0, 0.0),
    ) -> None:
        """Initialize CPGEORotationalSymmetryConstraint and its configuration state.

        Args:
            axis (str | Sequence[float]): Rotation or section axis in the form accepted by the
                operation.
            order (int): Rotational repetition count, or interpolation order for the selected
                operation.
            center (Sequence[float]): Cartesian center of the rotation or geometric construction.
        """
        super().__init__()
        if isinstance(axis, str):
            axes = {
                "x": (1.0, 0.0, 0.0),
                "y": (0.0, 1.0, 0.0),
                "z": (0.0, 0.0, 1.0),
            }
            if axis.lower() not in axes:
                raise ValueError("axis must be 'x', 'y', 'z' or a 3-vector.")
            axis = axes[axis.lower()]
        direction = np.asarray(axis, dtype=float)
        norm = np.linalg.norm(direction)
        if direction.shape != (3,) or norm == 0:
            raise ValueError("axis must be a non-zero 3-vector.")
        self.axis = direction / norm
        self.order = int(order)
        if self.order < 2:
            raise ValueError("order must be at least 2.")
        self.center = np.asarray(center, dtype=float)
        if self.center.shape != (3,):
            raise ValueError("center must contain three coordinates.")

    def transform(self) -> np.ndarray:
        """Return one rotation period about the configured center and axis."""
        return cpgeo.symmetry_rotation(self.axis, self.order, point=self.center)


class CPGEOSurfaceRelationConstraint(SurfaceRelationConstraint["CPGEOSurface"]):
    """Copy CPGEO topology and transformed control points to another surface."""

    def validate_surface(self, surface: CPGEOSurface) -> None:
        """Validate surface.

        Args:
            surface (CPGEOSurface): Surface interface to register, evaluate, or constrain.
        """
        super().validate_surface(surface)
        from .cpgeo_surface import CPGEOSurface

        if not isinstance(surface, CPGEOSurface):
            raise TypeError("CPGEO surface relations require CPGEO surfaces.")

    def _copy_surface_data(self, surface: CPGEOSurface) -> None:
        """Copy surface data.

        Args:
            surface (CPGEOSurface): Surface interface to register, evaluate, or constrain.
        """
        source = surface.model
        rotation, shift = self._pose_transform()
        self.related._cap_disks = None
        if surface._cap_disks is not None:
            self.related._cap_disks = surface._cap_disks.copy()
            self.related._cap_disks[:, :3] = surface._cap_disks[:, :3] @ rotation.T + shift
        state = source.snapshot()
        points = surface.control_points.detach()
        transformed = points @ points.new_tensor(rotation.T) + points.new_tensor(shift)
        inverse = np.eye(4)
        inverse[:3, :3] = rotation.T
        inverse[:3, 3] = -rotation.T @ shift

        def in_related_frame(maps: np.ndarray) -> np.ndarray:
            """Conjugate CPGEO's 3-by-4 affine maps by the source-to-follower pose."""
            result = rotation @ maps @ inverse
            result[:, :, 3] += shift
            return result

        generators = in_related_frame(state.generators)
        self.related.model = cpgeo.CPGEO(
            transformed.cpu().numpy(), state.triangles, state.influence_count,
            reference_nodes=state.reference_nodes,
            fixed_control_indices=state.fixed_control_indices, generators=generators,
            primary_direction=rotation @ state.primary_direction, seed_size=state.symmetry_spacing,
            min_triangle_angle_degrees=state.min_triangle_angle_degrees,
            max_normal_angle_degrees=state.max_normal_angle_degrees,
            restored_map=(state.correspondence, in_related_frame(state.transforms))
            if len(generators) else None,
        )
        self.related.control_points = transformed
        self.related._bind_native_controls()
        self.related._is_first_initialize = surface._is_first_initialize
        if hasattr(surface, "_output_rsphere"):
            self.related._output_rsphere = surface._output_rsphere.copy()

    def _reinitialize_related(self) -> None:
        """Reinitialize related."""
        self.related.pre_load()
        self.related.reconstructed = True
