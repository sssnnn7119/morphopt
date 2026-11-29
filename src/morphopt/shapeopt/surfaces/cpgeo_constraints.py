"""Symmetry constraints for CPGEO control meshes."""

from __future__ import annotations

from collections.abc import Sequence
from typing import TYPE_CHECKING

import cpgeo
import numpy as np
import pyvista as pv
import torch
from scipy.spatial import cKDTree

from .base_constraints import (
    BaseSurfaceConstraints,
    SurfaceRelationConstraint,
    axis_rotation,
)

if TYPE_CHECKING:
    from .cpgeo_surface import CPGEOSurface


class _CPGEOSymmetryConstraint(BaseSurfaceConstraints["CPGEOSurface"]):
    """Share CPGEO control-mesh reconstruction and tensor-assignment helpers between symmetry
    projections.
    """

    def validate_surface(self, surface: CPGEOSurface) -> None:
        """Validate surface.

        Args:
            surface (CPGEOSurface): Surface interface to register, evaluate, or constrain.
        """
        from .cpgeo_surface import CPGEOSurface

        if not isinstance(surface, CPGEOSurface):
            raise TypeError("CPGEO symmetry constraints require a CPGEO surface.")

    _groups: torch.Tensor

    def _finish_reinitialize(
        self,
        surface: CPGEOSurface,
        vertices: np.ndarray,
        faces: np.ndarray,
        groups: np.ndarray,
    ) -> None:
        """Install the reconstructed control mesh and rebuild the backend and preload caches.

        Args:
            surface (CPGEOSurface): Surface interface to register, evaluate, or constrain.
            vertices (np.ndarray): Cartesian vertex coordinates with shape (num_vertices, 3).
            faces (np.ndarray): Face selection or mesh connectivity required by the selected surface
                operation.
            groups: Rows of equivalent controls in successive symmetry sectors.
        """
        device = surface.control_points.device
        self._groups = torch.as_tensor(groups, device=device, dtype=torch.long)
        indices = None
        if surface._fixed_points is not None:
            anchors = surface._fixed_points.cpu().numpy()
            # Sector replication drops controls on symmetry seams and poles.
            # Reinsert those anchors in the spherical chart of the rebuilt mesh.
            distances, indices = cKDTree(vertices).query(anchors)
            missing = distances > 1e-8
            vertices[indices[~missing]] = anchors[~missing]
            if missing.any():
                with cpgeo.CPGEO(vertices, faces, surface.model.snapshot().influence_count) as mesh_model:
                    knots = mesh_model.reference_nodes
                mesh = pv.PolyData.from_regular_faces(vertices, faces)
                cells, hits = mesh.find_closest_cell(anchors[missing], return_closest_point=True)
                triangles = faces[np.atleast_1d(cells)]
                a, b, c = vertices[triangles].transpose(1, 0, 2)
                normal = np.cross(b - a, c - a)
                denom = np.einsum("ij,ij->i", normal, normal)
                offsets = np.asarray(hits) - a
                u = np.einsum("ij,ij->i", np.cross(offsets, c - a), normal) / denom
                v = np.einsum("ij,ij->i", np.cross(b - a, offsets), normal) / denom
                weights = np.column_stack((1 - u - v, u, v))
                new_knots = np.einsum("ij,ijk->ik", weights, knots[triangles])
                new_knots /= np.linalg.norm(new_knots, axis=1, keepdims=True)
                faces = cpgeo.triangulate_reference(np.vstack((knots, new_knots)))
                indices[missing] = len(vertices) + np.arange(missing.sum())
                vertices = np.vstack((vertices, anchors[missing]))
            # A replicated cap control and its symmetry copies belong to the
            # same fixed region, including when ring counts and sector counts differ.
            fixed = np.zeros(len(vertices), dtype=bool)
            fixed[indices[~missing]] = True
            # Clipping a triangle on a fixed cap creates new seam vertices.
            # Transfer the fixed region from its source faces before replication.
            state = surface.model.snapshot()
            old_fixed = surface._fixed_indices.cpu().numpy()
            cap_faces = state.triangles[np.isin(state.triangles, old_fixed).all(axis=1)]
            if len(cap_faces):
                source = groups[:, 0]
                distance, _ = cKDTree(state.control_points).query(vertices[source])
                cut = source[distance > 1e-8]
                if len(cut):
                    caps = pv.PolyData.from_regular_faces(state.control_points, cap_faces)
                    _, closest = caps.find_closest_cell(vertices[cut], return_closest_point=True)
                    fixed[cut] = np.linalg.norm(vertices[cut] - closest, axis=1) <= 1e-8
            copies = groups[fixed[groups].any(axis=1)].ravel()
            extra = np.setdiff1d(copies, indices)
            indices = np.concatenate((indices, extra))
        surface.control_points = vertices
        surface._capture_fixed_controls(indices)
        surface.model.replace_control_mesh(vertices, faces)
        surface.pre_load()
        surface.reconstructed = True


class CPGEOMirrorConstraint(_CPGEOSymmetryConstraint):
    """Mirror a CPGEO control mesh across a coordinate plane."""

    def __init__(self, plane: str = "yz", offset: float = 0.0) -> None:
        """Initialize CPGEOMirrorConstraint and its configuration state.

        Args:
            plane (str): Coordinate plane used for mirror symmetry.
            offset (float): Signed plane or surface offset in model length units.
        """
        self.plane = plane.lower()
        if self.plane not in {"xy", "xz", "yz"}:
            raise ValueError("plane must be one of 'xy', 'xz' or 'yz'.")
        self.offset = float(offset)

    def apply(self, surface: CPGEOSurface) -> None:
        """Apply the CPGEOMirrorConstraint state.

        Args:
            surface (CPGEOSurface): Surface interface to register, evaluate, or constrain.
        """
        axis = {"yz": 0, "xz": 1, "xy": 2}[self.plane]
        source, target = self._groups.T
        points = surface.control_points[source]
        reflected = points.clone()
        # A seam vertex maps to itself and can move only within the mirror plane.
        reflected[:, axis] = torch.where(source == target, self.offset, 2 * self.offset - points[:, axis])
        surface.set_surface_parameters(surface.control_points.index_copy(0, target, reflected))

    def reinitialize(self, surface: CPGEOSurface) -> None:
        """Reinitialize the CPGEOMirrorConstraint state.

        Args:
            surface (CPGEOSurface): Surface interface to register, evaluate, or constrain.
        """
        surface.synchronize()
        vertices, faces, groups = surface.model.symmetry_mirror(self.plane, self.offset)
        self._finish_reinitialize(surface, vertices, faces, groups)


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

    def apply(self, surface: CPGEOSurface) -> None:
        """Apply the CPGEORotationalSymmetryConstraint state.

        Args:
            surface (CPGEOSurface): Surface interface to register, evaluate, or constrain.
        """
        source = self._groups[:, 0]
        points = surface.control_points[source]
        center = points.new_tensor(self.center)
        axis = points.new_tensor(self.axis)
        on_axis = source == self._groups[:, 1]
        relative = points - center
        relative = torch.where(on_axis[:, None], (relative @ axis)[:, None] * axis, relative)
        updated = surface.control_points.index_copy(0, source, relative + center)
        for step in range(1, self.order):
            rotation = points.new_tensor(axis_rotation(self.axis, 2.0 * np.pi * step / self.order))
            target = self._groups[:, step]
            updated = updated.index_copy(0, target[~on_axis], relative[~on_axis] @ rotation.T + center)
        surface.set_surface_parameters(updated)

    def reinitialize(self, surface: CPGEOSurface) -> None:
        """Reinitialize the CPGEORotationalSymmetryConstraint state.

        Args:
            surface (CPGEOSurface): Surface interface to register, evaluate, or constrain.
        """
        vertices = surface.control_points.detach().cpu().numpy().copy()
        align = self._align_axis_to_z(self.axis)
        vertices = (vertices - self.center) @ align.T
        state = surface.model.snapshot()
        with cpgeo.CPGEO(vertices, state.triangles, state.influence_count) as aligned:
            vertices, faces, groups = aligned.symmetry_rotational(self.order)
        vertices = vertices @ align + self.center
        self._finish_reinitialize(surface, vertices, faces, groups)

    @staticmethod
    def _align_axis_to_z(axis: np.ndarray) -> np.ndarray:
        """Construct a rotation that aligns the normalized symmetry axis with positive Z.

        Args:
            axis (np.ndarray): Rotation or section axis in the form accepted by the operation.

        Returns:
            np.ndarray: Rotation matrix with shape (3, 3).
        """
        target = np.array([0.0, 0.0, 1.0])
        cross = np.cross(axis, target)
        cosine = float(np.dot(axis, target))
        if np.linalg.norm(cross) < 1e-12:
            return np.eye(3) if cosine > 0 else np.diag([1.0, -1.0, -1.0])
        skew = np.array(
            [
                [0.0, -cross[2], cross[1]],
                [cross[2], 0.0, -cross[0]],
                [-cross[1], cross[0], 0.0],
            ]
        )
        return np.eye(3) + skew + skew @ skew / (1.0 + cosine)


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
