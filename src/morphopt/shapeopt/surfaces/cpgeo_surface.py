from __future__ import annotations

from pathlib import Path
from tempfile import TemporaryDirectory
from typing import TYPE_CHECKING
from zipfile import ZIP_DEFLATED, ZipFile

import cpgeo
import numpy as np
import pyvista as pv
import torch
from scipy.spatial import Delaunay, cKDTree

from ...constants import CONSTANT
from .base_constraints import BaseSurfaceConstraints
from .base_surface import ControlPointSurface, SurfaceExportFormat
from .cpgeo_constraints import (
    CPGEOMirrorConstraint,
    CPGEORotationalSymmetryConstraint,
    CPGEOSurfaceRelationConstraint,
    _CPGEOSymmetryConstraint,
)
from .mesh_surface import _save_triangle_stl

if TYPE_CHECKING:
    from multiprocessing.pool import Pool

    from torchfea.cad.builder import OCCBuilder

    from ...optcore.modelparams.parts.cad_part import CADMeshingMixin


class CPGEOSurface(ControlPointSurface):
    """Represent a closed CPGEO surface with a triangular control mesh.

    The PyTorch control-point tensor carries design-variable gradients. The CPGEO backend
    supplies basis coefficients, reconstruction, STL sampling, and STEP patch fitting.
    Call synchronize() before reading backend geometry after changing live control points.
    """

    export_formats = (SurfaceExportFormat.STL, SurfaceExportFormat.STEP)

    is_discrete = True
    mirror: type[CPGEOMirrorConstraint] = CPGEOMirrorConstraint
    rotate: type[CPGEORotationalSymmetryConstraint] = CPGEORotationalSymmetryConstraint
    relate: type[CPGEOSurfaceRelationConstraint] = CPGEOSurfaceRelationConstraint

    def __init__(
        self,
        surface: cpgeo.CPGEO,
        init_size: float,
    ):
        """Initialize CPGEOSurface and its configuration state.

        Args:
            surface (cpgeo.CPGEO): Surface interface to register, evaluate, or constrain.
            init_size (float): Target CPGEO reconstruction spacing in model length units.
        """
        super().__init__()
        self.is_updatable = True

        self.model: cpgeo.CPGEO = surface
        """The CPGEO surface model."""

        self._cps = torch.from_numpy(self.model.control_points).to(
            torch.get_default_device()
        )

        self.init_size = init_size
        self._symmetry: _CPGEOSymmetryConstraint | None = None
        self._cap_disks: np.ndarray | None = (
            None  # Bottom and head rows: center XYZ, radius.
        )
        self._fixed_indices: torch.Tensor | None = (
            None  # Rows in the current control mesh.
        )
        self._fixed_points: torch.Tensor | None = (
            None  # Reference coordinates, in the same order.
        )

        self._bind_native_controls()
        self.reconstructed = False
        self._is_first_initialize = True
        """Flag to indicate whether it is the first initialization, used for controlling the initial volume calculation."""

        self._output_rsphere: np.ndarray
        """The output spherical parameterization points for visualization or debugging."""

    def add_constraint(self, constraint: BaseSurfaceConstraints) -> CPGEOSurface:
        """Register interacting symmetries on one shared control mesh."""
        if isinstance(constraint, _CPGEOSymmetryConstraint):
            if self._symmetry is not None:
                self._symmetry.add_generator(constraint)
                return self
            self._symmetry = constraint
        return super().add_constraint(constraint)

    def _bind_native_controls(self, state=None) -> None:
        """Bind the fixed labels of the current control mesh to their coordinates."""
        state = self.model.snapshot() if state is None else state
        indices = state.fixed_control_indices
        self._primary = None
        if len(state.correspondence):
            primary, images, actions = torch.as_tensor(
                state.correspondence, dtype=torch.long, device=self._cps.device
            ).T
            self._primary = primary
            self._images = images
            self._maps = self._cps.new_tensor(state.transforms)[actions]
        if len(indices) == 0 and self._cap_disks is None:
            self._fixed_indices = self._fixed_points = None
        else:
            self._fixed_indices = torch.as_tensor(
                indices, dtype=torch.long, device=self._cps.device
            )
            self._fixed_points = self._cps.detach().index_select(0, self._fixed_indices)

    def set_control_points(self, values, *, force: bool = False) -> None:
        """Commit physical coordinates and refresh the tensor and its fixed anchors."""
        if isinstance(values, torch.Tensor):
            values = values.detach().cpu().numpy()
        self.model.set_control_points(values, force=force)
        state = self.model.snapshot()
        self.control_points = state.control_points
        self._bind_native_controls(state)

    def set_surface_parameters(self, x: torch.Tensor) -> None:
        """Transform primary design coordinates to every image and pin the stored fixed controls."""
        points = x.reshape_as(self._cps)
        if self._primary is not None:
            values = torch.einsum("nij,nj->ni", self._maps[:, :, :3], points[self._primary]) + self._maps[:, :, 3]
            points = torch.zeros_like(points).index_copy(0, self._images, values)
        if self._fixed_indices is not None:
            points = points.index_copy(
                0, self._fixed_indices.to(points.device), self._fixed_points.to(points)
            )
        self._cps = points

    @property
    def end_node_set_names(self) -> tuple[str, ...]:
        """Node sets supported by the fixed end disks of this surface."""
        return ("Bottom", "Head") if self._cap_disks is not None else ()

    def _disk_candidates(self, nodes: np.ndarray) -> dict[str, np.ndarray]:
        """Select points within the axial band and radius of each end disk.

        The height band scales with the surface seed size. For short cylinders it
        ends at the midplane, so the two sets always remain disjoint.
        """
        if self._cap_disks is None:
            return {}
        axis = self._cap_disks[1, :3] - self._cap_disks[0, :3]
        length = np.linalg.norm(axis)
        axis = axis / length
        band = min(
            self.init_size * CONSTANT.KERNEL.SURFACE.CPGEO_CAP_HEIGHT_RATIO, length / 2
        )
        result = {}
        for name, disk in zip(self.end_node_set_names, self._cap_disks):
            offsets = nodes - disk[:3]
            axial = offsets @ axis
            radial = np.linalg.norm(offsets - axial[:, None] * axis, axis=1)
            in_disk = (
                radial <= disk[3] + CONSTANT.KERNEL.BOUNDARY_PART.NODE_SET_TOLERANCE
            )
            result[name] = np.flatnonzero((np.abs(axial) < band) & in_disk)
        return result

    def get_node_sets(
        self, nodes: np.ndarray, *, node_uv: np.ndarray | None = None
    ) -> dict[str, np.ndarray]:
        """Select FE nodes inside each disk that also belong to its control patch.

        Each query inherits the label of the closest control knot on the reference
        sphere. A folded side wall can enter an end disk in physical space while
        its knots still belong to the side wall.

        Args:
            nodes: Cartesian coordinates of the FE surface nodes.
            node_uv: Matched CPGEO parameters in the same node order, required
                for a cylinder with fixed ends.

        Returns:
            Local node indices for Bottom and Head, or no sets for free ends.
        """
        if self._cap_disks is None:
            return {}
        if node_uv is None or len(node_uv) != len(nodes):
            raise ValueError(
                "CPGEO end sets require one matched UV coordinate per node."
            )

        # Older cap archives may contain the disks without their control indices.
        if self._fixed_indices is None:
            cap_controls = self._disk_candidates(self.model.control_points)
        else:
            fixed = self._fixed_indices.cpu().numpy()
            cap_controls = {
                name: fixed[local]
                for name, local in self._disk_candidates(
                    self._fixed_points.cpu().numpy()
                ).items()
            }

        knots = cKDTree(self.model.reference_nodes)
        sets = self._disk_candidates(nodes)
        for name, local in sets.items():
            reference = self.model.uv_to_reference(node_uv[local])
            _, nearest = knots.query(reference)
            sets[name] = local[np.isin(nearest, cap_controls[name])]
        return sets

    def synchronize(self):
        """Copy live geometric parameters to the external geometry representation."""
        self.model.control_points = self._cps.detach().cpu().numpy()

    def _basis_indices(self, basis: cpgeo.BasisValue) -> torch.Tensor:
        """Expand the native CSR row offsets into query and control indices for PyTorch."""
        counts = np.diff(basis.query_point_offsets).astype(np.intp)
        rows = np.repeat(np.arange(len(counts)), counts)
        return torch.as_tensor(
            np.stack((rows, basis.control_indices)),
            dtype=torch.long,
            device=self._cps.device,
        )

    def map(self, uv: torch.Tensor) -> torch.Tensor:
        """Map from UV space to 3D space using the CPGEO model.

        Args:
            uv (torch.Tensor): Surface parameter coordinates with shape (num_queries, 2).

        Returns:
            torch.Tensor: Evaluated Cartesian positions with shape (num_queries, 3), retaining
                control-point gradients.
        """
        uv_np = uv.detach().cpu().numpy().reshape(-1, 2)
        basis = self.model.basis_uv(uv_np)
        return self._map(
            self._cps.new_tensor(basis.value), self._basis_indices(basis), len(uv_np)
        )

    def get_normals(self, uv: torch.Tensor) -> torch.Tensor:
        """Compute normals at given UV coordinates using the CPGEO model.

        Args:
            uv (torch.Tensor): Surface parameter coordinates with shape (num_queries, 2).

        Returns:
            torch.Tensor: Oriented unit normals with shape (num_queries, 3).
        """
        uv_np = uv.detach().cpu().numpy().reshape(-1, 2)
        basis = self.model.basis_uv(uv_np, derivative=1)
        indices = self._basis_indices(basis)
        du, dv = self._cps.new_tensor(basis.first).T
        rdu = self._map(du, indices, len(uv_np))
        rdv = self._map(dv, indices, len(uv_np))

        normals = torch.cross(rdv, rdu, dim=1)
        normals = normals / torch.norm(normals, dim=1, keepdim=True)

        return normals * (1 if self.flip else -1)

    def initialize(self) -> None:
        """Establish symmetry and its fixed end caps before the first reconstruction."""
        self._is_first_initialize = True
        if self._symmetry is not None:
            self._symmetry.reinitialize(self)

    def _reconstruction_check(self):
        """Compare the largest and smallest control-point influence areas.

        Returns:
            bool: True when the influence-area ratio exceeds the configured reconstruction
                threshold.
        """

        state = self.model.snapshot()
        centers = state.reference_nodes[state.triangles].mean(axis=1)
        centers /= np.linalg.norm(centers, axis=1, keepdims=True)
        basis = self.model.basis_reference(centers)
        points = self.model.evaluate_reference(state.reference_nodes)
        a, b, c = points[state.triangles].transpose(1, 0, 2)
        areas = 0.5 * np.linalg.norm(np.cross(b - a, c - a), axis=1)
        counts = np.diff(basis.query_point_offsets).astype(np.intp)
        influence = np.bincount(
            basis.control_indices,
            weights=np.repeat(areas, counts),
            minlength=len(state.control_points),
        )
        return (
            influence.max()
            > CONSTANT.KERNEL.SURFACE.CPGEO_AREA_IMBALANCE_THRESHOLD * influence.min()
        )

    def reinitialize(self, iteration: int, *args: object, **kwargs: object) -> None:
        """Reconstruct the CPGEO control mesh when its sampling-area distribution becomes unbalanced.

        A new surface is reconstructed on its first iteration. A restored control mesh
        follows the same influence-area check as a continuing optimization.

        Args:
            iteration (int): Iteration index associated with the saved or current model state.
            *args: Additional positional arguments accepted by the shared interface.
            **kwargs: Additional keyword arguments accepted by the shared interface.
        """

        self.reconstructed = self._is_first_initialize or self._reconstruction_check()
        if self.reconstructed:
            self._reinitialize()
            self._is_first_initialize = False

    def _reinitialize(self):
        """Internal method to reinitialize the CPGEO model without checking."""
        self.synchronize()
        self.model.reconstruct(
            seed_size=self.init_size,
            smoothing_sweeps=CONSTANT.KERNEL.SURFACE.CPGEO_INITIAL_REFINEMENT_ITERATIONS,
            matching_alpha=CONSTANT.KERNEL.SURFACE.CPGEO_RECONSTRUCTION_MATCHING_ALPHA,
        )
        self.control_points = self.model.control_points
        self._bind_native_controls()
        self.pre_load()

    def get_preloaddata(
        self, pre_points: torch.Tensor = None, faces: torch.Tensor = None
    ):
        """Precompute sparse CPGEO basis stencils for surface integration and differentiation.

        Args:
            pre_points (torch.Tensor): Optional curvilinear parameter samples with shape
                (num_points, 2). Supply together with triangular faces; otherwise use refined
                reference-sphere samples.
            faces (torch.Tensor): Optional triangular connectivity indexing pre_points.

        Returns:
            ControlPointSurface.PreLoadData: Parameters, triangle connectivity, and sparse basis
                coefficients through second derivatives.
        """
        if pre_points is not None and faces is not None:
            # If external sample points are provided, use them directly.
            preload_uv = pre_points
            input_points = pre_points.detach().cpu().numpy()
            faces_np = faces.detach().cpu().numpy()
        else:
            # Use mesh vertices directly as preload points for CPGEO.
            state = self.model.snapshot()
            uv3_0 = state.reference_nodes
            faces_0 = state.triangles
            # Split each existing reference triangle into four. A fresh global
            # triangulation is unnecessary and can stall on tightly clustered knots.
            edge_pairs = faces_0[:, [0, 1, 1, 2, 2, 0]].reshape(-1, 2)
            edges, inverse = np.unique(
                np.sort(edge_pairs, axis=1), axis=0, return_inverse=True
            )
            ab, bc, ca = (inverse.reshape(-1, 3) + len(uv3_0)).T
            a, b, c = faces_0.T
            # Preload triangles use inward winding for signed-volume integration.
            faces_np = np.vstack(
                [
                    np.column_stack(corners)
                    for corners in (
                        (a, ca, ab),
                        (b, ab, bc),
                        (c, bc, ca),
                        (ab, ca, bc),
                    )
                ]
            )

            uv3_extra = (uv3_0[edges[:, 0]] + uv3_0[edges[:, 1]]) / 2
            uv3_extra = uv3_extra / np.linalg.norm(uv3_extra, axis=1, keepdims=True)

            preload_uv3 = np.vstack([uv3_0, uv3_extra])

            preload_uv = torch.from_numpy(self.model.reference_to_uv(preload_uv3)).to(
                torch.get_default_device()
            )
            input_points = preload_uv.cpu().numpy()

        # Precompute weights for vertex evaluation points (derivative 0, 1, 2)
        basis = self.model.basis_uv(input_points, derivative=2)
        du, dv = self._cps.new_tensor(basis.first).T
        second = self._cps.new_tensor(basis.second)
        return self.PreLoadData(
            uv=preload_uv,
            cp_weights=self._cps.new_tensor(basis.value),
            cp_weights_du=du,
            cp_weights_dv=dv,
            cp_weights_du2=second[:, 0, 0],
            cp_weights_dudv=second[:, 0, 1],
            cp_weights_dv2=second[:, 1, 1],
            indices=self._basis_indices(basis),
            faces=torch.as_tensor(faces_np, device=self._cps.device, dtype=torch.long),
        )

    def get_points_weight(self):
        """Compute vertex-based integration weights for CPGEO preload points.

        Uses vertex barycentric area weighting: each triangle contributes one-third of its area to
        each incident vertex.

        Returns:
            torch.Tensor: Reference surface-area quadrature weights aligned with the preloaded
                sample points.
        """
        r = self.get_r().detach()
        return self.preload_data.compute_point_weights(r)

    def write_surface(
        self,
        stem: str | Path,
        fmt: str,
        pools: Pool | None = None,
    ) -> Path:
        """Write the current surface as a sampled STL or a fitted B-spline STEP solid."""
        path = self._surface_path(stem, fmt)
        self.synchronize()
        if fmt == SurfaceExportFormat.STEP:
            self.model.export_step(path)
            return path
        # STL sampling redistributes vertices over the whole surface. Only control
        # mesh reconstruction needs to preserve the initial cap control points.
        r_sphere, cpfaces = self.model.sample_reference_mesh(
            seed_size=self.init_size,
            smoothing_sweeps=CONSTANT.KERNEL.SURFACE.CPGEO_OUTPUT_REFINEMENT_ITERATIONS,
        )
        r = self.model.evaluate_reference(r_sphere)

        self._output_rsphere = r_sphere

        if pools is None:
            _save_triangle_stl(r, cpfaces, path)
        else:
            pools.apply(_save_triangle_stl, (r, cpfaces, path))
        return path

    def load_geometry(
        self,
        part: CADMeshingMixin,
        context: OCCBuilder,
    ) -> list[int]:
        """Load geometry.

        Args:
            part (CADMeshingMixin): Part whose geometry, mesh, or named sets are processed.
            context (OCCBuilder): Active Gmsh/OCC builder owned by the caller's serialized geometry
                session.

        Returns:
            list[int]: Discrete face tags of the CPGEO boundary in the active assembly session.
        """
        return part.load_mesh_boundary(self._geometry_path)

    @staticmethod
    def _archive_path(filename: str | Path) -> Path:
        """Use NPZ for MorphOpt checkpoints and .cpgeo for standalone geometry."""
        path = Path(filename)
        return path if path.suffix in {".npz", ".cpgeo"} else Path(f"{path}.npz")

    def save(self, filename: str | Path) -> None:
        """Save native geometry and the optional named end disks.

        Args:
            filename: Checkpoint stem or NPZ path. An explicit .cpgeo path saves
                only the native model, including its fixed control indices.
        """
        path = self._archive_path(filename)
        self.synchronize()
        if path.suffix == ".cpgeo":
            self.model.save(path)
            return
        with TemporaryDirectory(dir=path.parent) as directory:
            archive = Path(directory) / path.name
            with ZipFile(archive, "w", compression=ZIP_DEFLATED) as npz:
                with npz.open("model.cpgeo", "w") as entry:
                    self.model.save(entry)
                if self._cap_disks is not None:
                    with npz.open("cap_disks.npy", "w") as entry:
                        np.save(entry, self._cap_disks, allow_pickle=False)
            archive.replace(path)

    @staticmethod
    def _load_checkpoint(state: np.lib.npyio.NpzFile) -> cpgeo.CPGEO:
        """Restore a native model or the array-based checkpoints written before CPGEO 2.1.8."""
        if "model.cpgeo" in state.files:
            with state.zip.open("model.cpgeo") as entry:
                return cpgeo.CPGEO.load(entry)

        symmetry = {}
        if "symmetry_generators" in state:
            # Earlier checkpoints include the homogeneous fourth row.
            symmetry = dict(
                generators=state["symmetry_generators"][:, :3],
                seed_size=state["symmetry_spacing"].item(),
                primary_direction=state["primary_direction"],
                min_triangle_angle_degrees=state["min_triangle_angle_degrees"].item(),
                max_normal_angle_degrees=state["max_normal_angle_degrees"].item(),
                restored_map=(state["correspondence"], state["transforms"][:, :3]),
            )
        return cpgeo.CPGEO(
            state["control_points"], state["cp_faces"], state["knot_influence_num"].item(),
            reference_nodes=state.get("reference_nodes"),
            fixed_control_indices=state.get("fixed_control_indices", state.get("cap_indices")),
            **symmetry,
        )

    def load(self, filename: str | Path) -> None:
        """Load native CPGEO geometry and restore end controls when the archive declares them."""
        path = self._archive_path(filename)
        if path.suffix == ".cpgeo":
            self.model = cpgeo.CPGEO.load(path)
            self._cap_disks = None
        else:
            with np.load(path, allow_pickle=False) as state:
                self.model = self._load_checkpoint(state)
                self._cap_disks = state.get("cap_disks")
        self.control_points = self.model.control_points
        self._bind_native_controls()
        if self._symmetry is not None:
            self._symmetry.reinitialize(self)
        else:
            self.pre_load()
        self._is_first_initialize = False
        self.reconstructed = False

    def get_mesh(self):
        """Get the PyVista mesh from the synchronized CPGEO model.

        Returns:
            pv.PolyData: Triangular surface mesh with computed normals.

        Notes:
            The backend model supplies the coordinates. Call synchronize() first if the live PyTorch
            control points have changed since the last synchronization.
        """
        # Get current control point positions
        vertices = self.model.evaluate_reference(self.model.reference_nodes)
        faces = self.model.triangles

        # Create PyVista mesh (prepend face count for each triangle)
        faces_with_count = np.hstack([np.full((faces.shape[0], 1), 3), faces])
        mesh = pv.PolyData(vertices, faces_with_count)
        mesh.compute_normals(inplace=True)

        return mesh

    @classmethod
    def initialize_cylinder(
        cls,
        r0: float,
        length: float,
        seed_size: float,
        *,
        init_location=[0.0, 0.0, 0.0],
        perturbation_L: float = -1.0,
        fix_end_caps: bool = True,
        symmetries: tuple[_CPGEOSymmetryConstraint, ...] = (),
    ) -> CPGEOSurface:
        """Initialize the CPGEO surface for cylinder shape optimization.

        Args:
            r0 (float): The radius of the cylinder.
            length (float): The length of the cylinder.
            seed_size (float): Initial control-mesh and surface sampling spacing.
            init_location: The initial location of the surface. Default is [0., 0., 0.].
            perturbation_L: The perturbation length for initial shape. Default is -1. If < 0, no
                perturbation is applied.
            symmetries: Mirror and rotation constraints supplied to the native constructor.
            fix_end_caps: Hold both end disks fixed during shape updates and expose their
                Bottom and Head node sets. A free-ended cylinder still forms a closed shell.

        Returns:
            CPGEOSurface: The initialized CPGEO surface object.
        """
        num_segments_circ = max(3, round(2 * np.pi * r0 / seed_size))
        num_segments_axial = max(1, round(length / seed_size))

        # Generate cylinder vertices
        vertices = []
        for i in range(num_segments_axial + 1):
            z = length * i / num_segments_axial
            for j in range(num_segments_circ):
                # Clockwise rings give the CPGEO chart outward normals for flip=False.
                theta = -2 * np.pi * j / num_segments_circ

                # Base radius
                r_val = r0

                # Apply perturbation if specified
                if perturbation_L > 0:
                    r_val = r0 * (
                        1
                        + CONSTANT.KERNEL.SURFACE.CYLINDER_INITIAL_PERTURBATION_RATIO
                        * np.cos(2 * (z / length) * np.pi * (length / perturbation_L))
                    )

                x = r_val * np.cos(theta) + init_location[0]
                y = r_val * np.sin(theta) + init_location[1]
                z_final = z + init_location[2]

                vertices.append([x, y, z_final])

        # Generate faces (triangulate the cylinder surface)
        faces = []
        for i in range(num_segments_axial):
            for j in range(num_segments_circ):
                # Current ring
                v00 = i * num_segments_circ + j
                v01 = i * num_segments_circ + (j + 1) % num_segments_circ
                # Next ring
                v10 = (i + 1) * num_segments_circ + j
                v11 = (i + 1) * num_segments_circ + (j + 1) % num_segments_circ

                # Two triangles per quad
                faces.append([v00, v01, v10])
                faces.append([v01, v11, v10])

        # Triangulate the planar disks before fitting any CPGEO surface. The outermost
        # vertices are shared with the wall, so the pinned region includes the rim.
        cap_indices = []
        disks = []
        for ring, z in ((0, 0.0), (num_segments_axial, length)):
            start = ring * num_segments_circ
            rim = list(range(start, start + num_segments_circ))
            center = np.asarray(init_location, dtype=float) + [0, 0, z]
            radius = np.linalg.norm(np.asarray(vertices[start]) - center)
            disks.append([*center, radius])
            interior = len(vertices)
            vertices.append(center.tolist())
            layers = max(1, round(radius / seed_size))
            for layer in range(1, layers):
                r = radius * layer / layers
                count = max(3, round(2 * np.pi * r / seed_size))
                angles = -2 * np.pi * np.arange(count) / count
                offsets = np.column_stack(
                    (r * np.cos(angles), r * np.sin(angles), np.zeros(count))
                )
                vertices.extend((center + offsets).tolist())
            ids = np.array(rim + list(range(interior, len(vertices))))
            cap_indices.extend(ids)
            # Qhull orders 2D simplices counterclockwise; the cylinder wall
            # uses clockwise winding as viewed from above.
            triangles = ids[Delaunay(np.asarray(vertices)[ids, :2]).simplices]
            faces.extend(triangles if ring == 0 else triangles[:, ::-1])

        # Create CPGEO model
        cpgeo_model = cpgeo.CPGEO(
            generators=[item.transform() for item in symmetries] or None, seed_size=seed_size,
            control_points=np.array(vertices),
            triangles=np.array(faces),
            fixed_control_indices=cap_indices if fix_end_caps else None,
            influence_count=min(
                CONSTANT.KERNEL.SURFACE.CPGEO_KNOT_INFLUENCE_COUNT, len(vertices) - 1
            ),
        )

        surface = cls(cpgeo_model, init_size=seed_size)
        for symmetry in symmetries:
            surface.add_constraint(symmetry)
        if fix_end_caps:
            surface._cap_disks = np.asarray(disks)
        return surface

    @classmethod
    def initialize_Sphere(
        cls,
        r0: float,
        seed_size: float,
        init_location=[0.0, 0.0, 0.0],
        *,
        symmetries: tuple[_CPGEOSymmetryConstraint, ...] = (),
    ):
        """Initialize the CPGEO surface for sphere shape optimization.

        Args:
            r0 (float): The radius of the sphere.
            seed_size (float): The size of the mesh seed.
            symmetries: Mirror and rotation constraints supplied to the native constructor.
            init_location: The initial location of the surface. Default is [0., 0., 0.].

        Returns:
            CPGEOSurface: The initialized CPGEO surface object.
        """
        # Estimate number of points based on surface area and seed size
        area = 4 * np.pi * r0**2
        num_points = int(area / (seed_size**2))

        # Generate points using Fibonacci Lattice for uniform spherical distribution
        indices = np.arange(0, num_points, dtype=float) + 0.5
        phi = (
            np.arccos(1 - 2 * indices / num_points)
            + CONSTANT.KERNEL.SURFACE.SPHERE_POLE_OFFSET
        )  # avoid the pole singularity
        theta = np.pi * (1 + 5**0.5) * indices

        x = -r0 * np.cos(theta) * np.sin(phi) + init_location[0]
        y = r0 * np.sin(theta) * np.sin(phi) + init_location[1]
        z = r0 * np.cos(phi) + init_location[2]

        vertices = np.stack((x, y, z), axis=-1)

        # Reference triangulation winds outward. MorphOpt's CPGEO control meshes
        # use the opposite winding so an exterior surface has outward UV normals.
        vertices_relative = (vertices - np.array(init_location)) / r0
        faces = cpgeo.triangulate_reference(vertices_relative)[:, ::-1]

        # Create CPGEO model
        cpgeo_model = cpgeo.CPGEO(
            generators=[item.transform() for item in symmetries] or None, seed_size=seed_size,
            control_points=vertices,
            triangles=faces,
            influence_count=min(
                CONSTANT.KERNEL.SURFACE.CPGEO_KNOT_INFLUENCE_COUNT, len(vertices) - 1
            ),
        )

        # Create interface
        surface = cls(cpgeo_model, init_size=seed_size)
        for symmetry in symmetries:
            surface.add_constraint(symmetry)
        return surface

    def match_coordinates(
        self,
        surf_node_idx: np.ndarray,
        surf_nodes: np.ndarray,
        batch_size: int | None = None,
    ):
        """Project finite-element surface nodes onto the synchronized CPGEO geometry.

        Matched parameters and global node indices are retained for subsequent differentiable
        geometry updates.

        Args:
            surf_node_idx (np.ndarray): Global FE node indices corresponding to surf_nodes.
            surf_nodes (np.ndarray): Cartesian coordinates of assigned surface nodes, shape
                (num_nodes, 3).
            batch_size (int | None): Maximum number of points processed together during coordinate
                matching.

        Returns:
            np.ndarray: Projected Cartesian positions with shape (num_nodes, 3), in input-node
                order. The matched (u, v) parameters are stored separately in surf_node_uv.
        """

        nodes = surf_nodes
        self.surf_node_idx = surf_node_idx

        N = nodes.shape[0]

        # evaluate surface at seed points (M x 3)
        preuv = self.model.reference_to_uv(self._output_rsphere)

        r0 = self.model.evaluate_uv(preuv)  # (M, 3)

        # Start each projection at the nearest sampled surface point.
        _, min_dist_uv_idx = cKDTree(r0).query(nodes)

        min_dist_uv = preuv[min_dist_uv_idx]  # (N, 2)

        # --- Newton refinement in batches (reduces peak memory) ---
        max_iter = CONSTANT.KERNEL.SURFACE.PROJECTION_ITERATIONS_CPGEO
        tol = CONSTANT.KERNEL.SURFACE.PROJECTION_TOLERANCE

        if batch_size is None:
            batch_limit = CONSTANT.KERNEL.SURFACE.PROJECTION_BATCH_SIZE_CPGEO
            batch_size = min(N, batch_limit)

        uv_out = np.empty((N, 2), dtype=float)

        for start in range(0, N, batch_size):
            end = min(N, start + batch_size)
            uv = min_dist_uv[start:end].copy()
            pts = nodes[start:end]

            for it in range(max_iter):
                r, rdot, rdot2 = self.model.evaluate_uv(uv, derivative=2)

                ru = rdot[:, :, 0]
                rv = rdot[:, :, 1]
                ruu = rdot2[:, :, 0, 0]
                ruv = rdot2[:, :, 0, 1]
                rvv = rdot2[:, :, 1, 1]

                diff = r - pts
                gu = np.einsum("ij,ij->i", diff, ru)
                gv = np.einsum("ij,ij->i", diff, rv)
                gnorm = np.sqrt(gu * gu + gv * gv)

                if np.all(gnorm < tol):
                    break

                A = np.einsum("ij,ij->i", ru, ru) + np.einsum("ij,ij->i", diff, ruu)
                B = np.einsum("ij,ij->i", ru, rv) + np.einsum("ij,ij->i", diff, ruv)
                C = np.einsum("ij,ij->i", rv, rv) + np.einsum("ij,ij->i", diff, rvv)

                det = A * C - B * B
                det_reg = det.copy()
                regularization = (
                    CONSTANT.KERNEL.SURFACE.PROJECTION_REGULARIZATION_TOLERANCE
                )
                det_reg[np.abs(det_reg) < regularization] = regularization

                du = -(C * gu - B * gv) / det_reg
                dv = -(-B * gu + A * gv) / det_reg
                delta = np.stack([du, dv], axis=1)

                f = np.einsum("ij,ij->i", diff, diff)

                uv_new = uv.copy()
                f_best = f.copy()
                accept = np.zeros(f.shape, dtype=bool)

                uv_step = uv + delta
                r_step = self.model.evaluate_uv(uv_step)
                f_step = np.einsum("ij,ij->i", (r_step - pts), (r_step - pts))
                improved = f_step < f_best
                if improved.any():
                    uv_new[improved] = uv_step[improved]
                    f_best[improved] = f_step[improved]
                    accept[improved] = True

                if not np.all(accept):
                    remaining = ~accept
                    for k in range(
                        1, CONSTANT.KERNEL.SURFACE.PROJECTION_LINE_SEARCH_STEPS + 1
                    ):
                        alpha = CONSTANT.KERNEL.SURFACE.PROJECTION_LINE_SEARCH_DECAY**k
                        uv_try = uv + alpha * delta
                        r_try = self.model.evaluate_uv(uv_try)
                        f_try = np.einsum("ij,ij->i", (r_try - pts), (r_try - pts))

                        improved = (f_try < f_best) & remaining
                        if improved.any():
                            uv_new[improved] = uv_try[improved]
                            f_best[improved] = f_try[improved]
                            accept[improved] = True
                            remaining = ~accept

                        if not remaining.any():
                            break

                uv = uv_new.copy()

            uv_out[start:end] = uv
        self.surf_node_uv = uv_out

        return self.model.evaluate_uv(uv_out)
