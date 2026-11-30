"""Symmetry constraints for CPGEO control meshes."""

from __future__ import annotations

from abc import abstractmethod
from collections.abc import Sequence
from typing import TYPE_CHECKING

import cpgeo
import numpy as np
import torch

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

    replicate_primary: bool

    def __init__(self) -> None:
        self._additional_symmetries: list[_CPGEOSymmetryConstraint] = []
        self._primary: torch.Tensor | None = None
        self._bound_model: cpgeo.CPGEO | None = None

    def add_generator(self, generator: _CPGEOSymmetryConstraint) -> None:
        """Include another symmetry when CPGEO next builds the shared control map."""
        self._additional_symmetries.append(generator)
        self._bound_model = None

    @abstractmethod
    def transform(self) -> np.ndarray:
        """Return the homogeneous transform for one application of this generator."""

    def reinitialize(self, surface: CPGEOSurface, *, mesh_rebuilt: bool = False) -> None:
        """Bind the initial geometry or refresh the control correspondence after remeshing."""
        initial = self._bound_model is not surface.model
        if not initial and not mesh_rebuilt:
            return
        generators = [self, *self._additional_symmetries]
        fixed = surface._fixed_indices
        if not mesh_rebuilt:
            surface.synchronize()
        plan = surface.model.symmetry(
            [generator.transform() for generator in generators],
            apply=True,
            seed_size=surface.init_size,
            fixed_control_indices=None if fixed is None else fixed.cpu().numpy(),
            replicate_primary=all(generator.replicate_primary for generator in generators),
        )
        surface.control_points = plan.control_points
        if fixed is not None:
            fixed_prefix = np.arange(plan.fixed_count)
            surface._capture_fixed_controls(fixed_prefix)
        points = surface.control_points
        # Each relation assigns one output control to a primary and a shared transform.
        primary, images, actions = plan.relations.T
        self._primary = torch.as_tensor(primary, device=points.device, dtype=torch.long)
        self._images = torch.as_tensor(images, device=points.device, dtype=torch.long)
        actions = torch.as_tensor(actions, device=points.device, dtype=torch.long)
        self._maps = points.new_tensor(plan.transforms[:, :3])[actions]
        surface.pre_load()
        self._bound_model = surface.model
        surface.reconstructed = True

    def apply(self, surface: CPGEOSurface) -> None:
        """Propagate primary-control coordinates and gradients through the native affine map."""
        points = surface.control_points[self._primary]
        transformed = torch.einsum("nij,nj->ni", self._maps[:, :, :3], points) + self._maps[:, :, 3]
        surface.set_surface_parameters(torch.zeros_like(surface.control_points).index_copy(0, self._images, transformed))


class CPGEOMirrorConstraint(_CPGEOSymmetryConstraint):
    """Mirror a CPGEO control mesh across a coordinate plane."""

    def __init__(self, plane: str = "yz", offset: float = 0.0, *, replicate_primary: bool = True) -> None:
        """Initialize CPGEOMirrorConstraint and its configuration state.

        Args:
            plane (str): Coordinate plane used for mirror symmetry. The positive side is retained.
            replicate_primary: Copy fixed controls from the primary half to the other half.
            offset (float): Signed plane or surface offset in model length units.
        """
        super().__init__()
        self.replicate_primary = replicate_primary
        self.plane = plane.lower()
        if self.plane not in {"xy", "xz", "yz"}:
            raise ValueError("plane must be one of 'xy', 'xz' or 'yz'.")
        self.offset = float(offset)

    def transform(self) -> np.ndarray:
        """Return the homogeneous reflection about the offset mirror plane."""
        return cpgeo.symmetry_mirror(self.plane, offset=self.offset)


class CPGEORotationalSymmetryConstraint(_CPGEOSymmetryConstraint):
    """Apply finite rotational symmetry to a CPGEO control mesh."""

    def __init__(
        self,
        axis: str | Sequence[float] = "z",
        order: int = 2,
        center: Sequence[float] = (0.0, 0.0, 0.0),
        *,
        replicate_primary: bool = True,
    ) -> None:
        """Initialize CPGEORotationalSymmetryConstraint and its configuration state.

        Args:
            axis (str | Sequence[float]): Rotation or section axis in the form accepted by the
                operation.
            order (int): Rotational repetition count, or interpolation order for the selected
                operation.
            center (Sequence[float]): Cartesian center of the rotation or geometric construction.
            replicate_primary: Copy fixed controls from the primary angular sector to every period.
        """
        super().__init__()
        self.replicate_primary = replicate_primary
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
        self.related._fixed_indices = surface._fixed_indices
        self.related._fixed_points = None
        if surface._fixed_points is not None:
            points = surface._fixed_points
            self.related._fixed_points = points @ points.new_tensor(rotation.T) + points.new_tensor(shift)
        state = source.snapshot()
        self.related.model = cpgeo.CPGEO(state.control_points, state.triangles, state.influence_count)
        self.related._is_first_initialize = surface._is_first_initialize
        if hasattr(surface, "_output_rsphere"):
            self.related._output_rsphere = surface._output_rsphere.copy()

    def _reinitialize_related(self) -> None:
        """Reinitialize related."""
        self.related.pre_load()
        self.related.reconstructed = True
