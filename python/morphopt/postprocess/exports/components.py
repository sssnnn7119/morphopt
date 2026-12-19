"""Write the native checkpoints used by the saved design views."""

from __future__ import annotations

import json
import shutil
from collections import Counter
from collections.abc import Iterator
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import NotRequired, TypedDict

import numpy as np
import pyvista as pv

from ...constants import CONSTANT
from ...utils.paths import sanitize_name
from ..archive import OptimizationArchive
from ..snapshots import SavedComponent


class _ComponentSelection(TypedDict):
    category: str
    name: str
    mode: str
    options: NotRequired[dict[str, object]]


def _settings(archive: OptimizationArchive, section: str, name: str) -> dict:
    """Find a component's archived settings without importing user scripts.

    Args:
        archive: Optimization result containing the selected component.
        section: Geometry or materials section of the definition.
        name: Registered name within the section.

    Returns:
        The archived node or an empty mapping for a view-only archive.
    """
    task = archive.folder / "scripts" / "MAIN_SCRIPT_FOR_RESTART.morph"
    if not task.is_file():
        return {}
    tree = json.loads(task.read_text(encoding="utf-8"))["root"]["children"]
    for group in tree:
        if group["kind"] == section:
            return next((n for n in group["children"] if n["name"] == name), {})
    return {}


def surface_formats(
    archive: OptimizationArchive, component: SavedComponent, iteration: int
) -> Iterator[tuple[str, tuple[str, ...], Path]]:
    """List available file formats in boundary registration order.

    Args:
        archive: Owning optimization archive.
        component: Boundary block in the selected VTM.
        iteration: Solved step, indexed from one.

    Yields:
        A surface type, its ordered file extensions and the native checkpoint path.
    """
    # The optimizer saves the updated parameters after each solve. Row k uses checkpoint k-1.
    folder = archive.log_folder / "geometry" / component.name
    for index in range(sum(key.startswith("surface_") for key in component.files)):
        path = folder / f"Surface-{index}_iter-{iteration - 1}.npz"
        if f"net_{index}" not in component.files or not path.is_file():
            yield "MeshSurface", ("stl",), path
        else:
            with np.load(path, allow_pickle=False) as state:
                bsp = "basis_types" in state.files
            if bsp:
                yield "BspSurface", ("stp",), path
            else:
                yield "CPGEOSurface", ("stl", "stp"), path


def _write_bsp_step(source: Path, target: Path) -> None:
    """Sew the exact periodic spline and its two planar end caps into a STEP solid.

    Args:
        source: Native B-spline checkpoint for a single cylinder.
        target: Destination STEP file.
    """
    from OCP.BRep import BRep_Tool
    from OCP.BRepBuilderAPI import (
        BRepBuilderAPI_MakeEdge,
        BRepBuilderAPI_MakeFace,
        BRepBuilderAPI_MakeSolid,
        BRepBuilderAPI_MakeWire,
        BRepBuilderAPI_Sewing,
    )
    from OCP.BRepLib import BRepLib
    from OCP.collections import Array1_double, Array1_int, Array2_gp_Pnt
    from OCP.Geom import Geom_BSplineSurface
    from OCP.gp import gp_Pnt
    from OCP.IFSelect import IFSelect_RetDone
    from OCP.STEPControl import STEPControl_ManifoldSolidBrep, STEPControl_Writer
    from OCP.TopoDS import TopoDS

    def axis(knots):
        values, counts = np.unique(knots, return_counts=True)
        breaks = Array1_double(1, len(values))
        mults = Array1_int(1, len(values))
        for index, (value, count) in enumerate(zip(values, counts), 1):
            breaks.SetValue(index, float(value))
            mults.SetValue(index, int(count))
        return breaks, mults

    with np.load(source, allow_pickle=False) as state:
        rows, columns = map(int, state["size"])
        degree = int(state["degree"].item())
        points = state["control_points"].reshape(rows, columns, 3)
        u, um = axis(state["knots_0"])
        # OCC extends periodic knots outside the base interval on its own.
        v, vm = axis(state["knots_1"][degree:-degree])
    poles = Array2_gp_Pnt(1, rows, 1, columns)
    for i, row in enumerate(points, 1):
        for j, point in enumerate(row, 1):
            poles.SetValue(i, j, gp_Pnt(*point))
    surface = Geom_BSplineSurface(poles, u, v, um, vm, degree, degree, False, True)
    seam = BRepBuilderAPI_Sewing(1e-7)
    seam.Add(BRepBuilderAPI_MakeFace(surface, 1e-7).Face())
    for end in (0.0, 1.0):
        edge = BRepBuilderAPI_MakeEdge(surface.UIso(end)).Edge()
        wire = BRepBuilderAPI_MakeWire(edge).Wire()
        seam.Add(BRepBuilderAPI_MakeFace(wire, True).Face())
    seam.Perform()
    shell = TopoDS.Shell(seam.SewedShape())
    solid = BRepBuilderAPI_MakeSolid(shell).Solid()
    if not BRep_Tool.IsClosed_s(shell) or not BRepLib.OrientClosedSolid_s(solid):
        raise ValueError("The B-spline cylinder does not form a closed solid.")
    writer = STEPControl_Writer()
    if (
        writer.Transfer(solid, STEPControl_ManifoldSolidBrep) != IFSelect_RetDone
        or writer.Write(str(target)) != IFSelect_RetDone
    ):
        raise OSError(f"Cannot write STEP file: {target}")


def _write_surfaces(
    archive, component, iteration, directory, mode, surface_formats_selected
):
    """Export each boundary from its native control net or its fixed triangle mesh.

    Args:
        archive: Optimization archive with the native geometry checkpoints.
        component: Selected boundary part.
        iteration: One-based history row.
        directory: Temporary destination for all the part's surface files.
        mode: Default formats or prefer STEP for every eligible surface.
        surface_formats_selected: Optional file extensions in surface order.
    """
    specs = list(surface_formats(archive, component, iteration))
    if surface_formats_selected is not None and len(surface_formats_selected) != len(
        specs
    ):
        raise ValueError("Select one format for each boundary surface.")
    node = _settings(archive, "geometry", component.name)
    surfaces = [n["params"] for n in node.get("children", []) if n["kind"] == "surface"]
    for index, (kind, formats, source) in enumerate(specs):
        ext = formats[-1] if mode == "all_surfaces_step" else formats[0]
        if surface_formats_selected is not None:
            ext = surface_formats_selected[index]
        if ext not in formats:
            raise ValueError(f"Invalid export format for surface {index}: {ext}")
        target = directory / f"surface_{index}.{ext}"
        if kind == "BspSurface":
            _write_bsp_step(source, target)
        elif kind == "CPGEOSurface" and (ext == "stp" or index < len(surfaces)):
            from ..._bindings import CPGEO

            model = CPGEO.load(source)
            if ext == "stp":
                model.fit_spline_patches().write_step(target)
            else:
                nodes, faces = model.sample_reference_mesh(
                    seed_size=surfaces[index]["seed_size"],
                    smoothing_sweeps=CONSTANT.KERNEL.SURFACE.CPGEO_OUTPUT_REFINEMENT_ITERATIONS,
                )
                pv.PolyData.from_regular_faces(
                    model.evaluate_reference(nodes), faces
                ).save(target)
        else:
            component.mesh(f"surface_{index}").triangulate().save(target)


def _write_material(archive, component, iteration, directory, mode, options):
    """Sample a clamped SIMP checkpoint for VTI density or exposed OBJ voxel faces.

    Args:
        archive: Optimization archive with native material checkpoints.
        component: Selected SIMP material.
        iteration: Completed material update to export.
        directory: Temporary destination for the material files.
        mode: Output as a density field or voxel surface.
        options: Voxel size and relative-density threshold for OBJ output.
    """
    from scipy.interpolate import NdBSpline
    from scipy.special import expit

    source = (
        archive.log_folder
        / "materials"
        / component.name
        / f"simp_material_iter_{iteration}.npz"
    )
    params = _settings(archive, "materials", component.name).get("params", {})
    if mode == "density_field" and (not params or not source.is_file()):
        # View-only archives can still provide the original sampled VTI.
        component.mesh("mesh_0").save(directory / "density.vti")
        return
    with np.load(source, allow_pickle=False) as state:
        size = state["bsp_size"]
        degree = int(state["degree"].item())
        lo, hi = state["bounding_box"].reshape(3, 2).T
        knots = tuple(
            np.pad(np.linspace(a, b, n - degree + 1), degree, mode="edge")
            for a, b, n in zip(lo, hi, size)
        )
        spline = NdBSpline(knots, state["cps"].reshape(size).astype(float), degree)
    if mode == "density_field":
        grid = component.mesh("mesh_0")
        rho = expit(spline(grid.points))
        ramp = rho / (1 + params["materialpenalty"] * (1 - rho))
        minimum = params["simp_ratio_min"]
        grid.point_data["density"] = (ramp * (1 - minimum) + minimum) * grid.field_data[
            "density_max"
        ][0]
        grid.save(directory / "density.vti")
        return
    voxel_size = options.get("voxel_size", CONSTANT.KERNEL.SIMP.EXPORT_VOXEL_SIZE)
    threshold = options.get("threshold", CONSTANT.KERNEL.SIMP.EXPORT_DENSITY_THRESHOLD)
    if not np.isfinite(voxel_size) or voxel_size <= 0 or not 0 <= threshold <= 1:
        raise ValueError(
            "Use a positive voxel size and a density threshold from zero to one."
        )
    counts = np.ceil((hi - lo) / voxel_size).astype(int)
    spacing = (hi - lo) / counts
    voxels = pv.ImageData(dimensions=counts + 1, origin=lo, spacing=spacing)
    keep = np.empty(voxels.n_cells, dtype=bool)
    batch = CONSTANT.KERNEL.SIMP.EXPORT_SAMPLE_BATCH_SIZE
    for start in range(0, voxels.n_cells, batch):
        stop = min(start + batch, voxels.n_cells)
        ijk = np.column_stack(
            np.unravel_index(np.arange(start, stop), counts, order="F")
        )
        keep[start:stop] = expit(spline(lo + (ijk + 0.5) * spacing)) > threshold
    if not keep.any():
        raise ValueError(
            "No voxel has a relative density above the selected threshold."
        )
    voxels.extract_cells(keep).extract_surface(algorithm="dataset_surface").save(
        directory / "voxels.obj"
    )


def export_design_components(
    folder: str,
    iteration: int,
    destination: str,
    selections: list[_ComponentSelection],
    overwrite: bool = False,
) -> list[Path]:
    """Stage and publish the selected design files without loading any archived code.

    Args:
        folder: Run directory containing checkpoints and VTM views.
        iteration: One-based completed step.
        destination: Output directory.
        selections: Component names, categories, export modes and optional settings.
        overwrite: Replace existing output files when enabled.

    Returns:
        List of published files including any sidecars.
    """
    if not selections:
        raise ValueError("Select at least one component output.")
    archive = OptimizationArchive(folder)
    if not 1 <= iteration <= archive.completed_iteration:
        raise ValueError("Select an iteration that has been fully saved.")

    with TemporaryDirectory(prefix="morphopt-components-") as staging:
        stage = Path(staging)
        components = {
            (cat, obj.name): obj
            for cat, obj in archive.visualizable_components(iteration)
        }
        names = Counter(sanitize_name(name) for _, name in components)
        for entry in selections:
            category, name = entry["category"], entry["name"]
            component = components[category, name]
            dirname = sanitize_name(name)
            directory = (
                stage / category / dirname if names[dirname] > 1 else stage / dirname
            )
            directory.mkdir(parents=True, exist_ok=True)
            mode = entry["mode"]
            options = entry.get("options", {})
            if mode in ("all_surfaces", "all_surfaces_step") and category == "Part":
                _write_surfaces(
                    archive,
                    component,
                    iteration,
                    directory,
                    mode,
                    options.get("surface_formats"),
                )
            elif mode in ("density_field", "voxel_obj") and category == "Material":
                _write_material(archive, component, iteration, directory, mode, options)
            else:
                raise ValueError(f"Unsupported {category} export mode: {mode}")
        output = Path(destination)
        files = sorted(
            path.relative_to(stage) for path in stage.rglob("*") if path.is_file()
        )
        if not overwrite:
            for relative in files:
                if (output / relative).exists():
                    raise FileExistsError(output / relative)
        for relative in files:
            target = output / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(stage / relative, target)
        return [output / relative for relative in files]
