"""Build post-processing scenes and render history frames without file I/O."""

from __future__ import annotations

from collections.abc import Iterator
from dataclasses import dataclass
from typing import TYPE_CHECKING, Any

from ..constants import CONSTANT
from .archive import OptimizationArchive
from .snapshots import SavedComponent

if TYPE_CHECKING:
    import numpy as np
    import pyvista as pv
    from pyvista.plotting.plotter import BasePlotter


@dataclass(frozen=True)
class DesignView:
    """One renderable view of an optimization design component."""

    key: str
    surface_index: int | None = None
    control_net: bool = False


def design_view_options(component: SavedComponent | None) -> tuple[DesignView, ...]:
    """Return the views supported by one design component.

    Boundary parts expose the complete assembly and one focused view per surface.  B-spline and
    CPGEO surfaces additionally expose their control net.  Other components, including SIMP
    materials, deliberately keep one view because they have no alternate geometric
    representation.

    Args:
        component (SavedComponent | None): Design component indexed in the iteration snapshot.

    Returns:
        tuple[DesignView, ...]: The views supported by one design component.
    """
    if component is None:
        return ()
    surface_count = sum(key.startswith("surface_") for key in component.files)
    if not surface_count:
        return (DesignView("default"),)
    views = [DesignView("all")]
    for index in range(surface_count):
        views.append(DesignView(f"surface:{index}", index))
        if f"net_{index}" in component.files:
            views.append(DesignView(f"surface:{index}:control-net", index, True))
    return tuple(views)


def configure_plotter(
    plotter: BasePlotter, background: str, *, light_intensity: float = 1.0
) -> None:
    """Configure a render window using an explicit caller-selected background.

    Args:
        plotter (BasePlotter): PyVista plotter receiving the scene; None creates a new plotter.
        background (str): Optional background color; None uses the active visualization palette.
        light_intensity (float): Multiplier applied to the renderer's light-kit intensities.
    """
    plotter.render_window.SetMultiSamples(0)
    plotter.render_window.SetAlphaBitPlanes(1)
    plotter.set_background(background)
    plotter.enable_lightkit()
    for renderer in plotter.renderers:
        for light in renderer.lights:
            light.intensity *= light_intensity
        renderer.SetUseDepthPeeling(False)
        renderer.SetUseOIT(True)


def apply_mesh_style(
    plotter: BasePlotter,
    *,
    ambient: float,
    diffuse: float,
    specular: float,
    specular_power: float,
    smooth_shading: bool = True,
) -> None:
    """Update lit mesh actors, preserving scalar maps, colors, and overlays.

    Args:
        plotter (BasePlotter): PyVista plotter receiving the scene; None creates a new plotter.
        ambient (float): Ambient surface-lighting coefficient.
        diffuse (float): Diffuse surface-lighting coefficient.
        specular (float): Specular surface-lighting coefficient.
        specular_power (float): Exponent controlling specular highlight sharpness.
        smooth_shading (bool): Use interpolated surface normals when True; otherwise use flat
            shading.
    """
    from pyvista import Actor

    for actor in plotter.actors.values():
        if isinstance(actor, Actor) and actor.prop.lighting:
            actor.prop.ambient = ambient
            actor.prop.diffuse = diffuse
            actor.prop.specular = specular
            actor.prop.specular_power = specular_power
            actor.prop.interpolation = "phong" if smooth_shading else "flat"


def add_design_component(
    plotter: BasePlotter,
    component: SavedComponent | None,
    *,
    geometry_color: str,
    ambient: float,
    diffuse: float,
    specular: float,
    specular_power: float,
    boundary_shell_opacity: float,
    view: DesignView | None = None,
    layers: dict[str, dict[str, Any]] | None = None,
) -> None:
    """Draw one design component with explicit visual properties.

    The default view displays the complete component.

    Args:
        plotter (BasePlotter): PyVista plotter receiving the scene; None creates a new plotter.
        component (SavedComponent | None): Design component indexed in the iteration snapshot.
        geometry_color (str): Base color of geometry actors that do not display a scalar field.
        ambient (float): Ambient surface-lighting coefficient.
        diffuse (float): Diffuse surface-lighting coefficient.
        specular (float): Specular surface-lighting coefficient.
        specular_power (float): Exponent controlling specular highlight sharpness.
        boundary_shell_opacity (float): Opacity of the exterior boundary when showing a complete
            multi-surface component.
        view (DesignView | None): Requested design-component view, including an optional surface
            or control-point net.
        layers: Independently styled mesh layers; overrides the exclusive view when supplied.
    """
    from pyvista import Actor

    if component is not None and layers is not None:
        for name, layer in layers.items():
            if layer["visible"] and layer["mesh_key"] in component.files:
                mesh = component.mesh(layer["mesh_key"])
                if "density_max" in mesh.field_data and "density" in mesh.point_data:
                    plot_density(
                        plotter,
                        mesh,
                        float(mesh.field_data["density_max"][0]),
                        name=name,
                        threshold=layer["density_threshold"],
                        colormap=layer["colormap"],
                        show_scalar_bar=layer["scalar_bar"],
                        color=None if layer["scalars"] else layer["color"],
                        opacity=layer["opacity"],
                        lighting=layer["lighting"],
                        show_edges=layer["edges"],
                        line_width=layer["line_width"],
                    )
                else:
                    add_scene_layer(plotter, mesh, layer, name=name)
        return

    if component is not None:
        existing = set(plotter.actors)
        surface_count = sum(key.startswith("surface_") for key in component.files)
        index = view.surface_index if view else None
        for key in component.files:
            if key.startswith("net_") or (
                index is not None and key != f"surface_{index}"
            ):
                continue
            mesh = component.mesh(key)
            if "density_max" in mesh.field_data and "density" in mesh.point_data:
                plot_density(plotter, mesh, float(mesh.field_data["density_max"][0]))
            elif mesh.n_points:
                plotter.add_mesh(
                    mesh,
                    name=key.replace("surface_", "surface-"),
                    color=geometry_color if surface_count else None,
                    smooth_shading=bool(surface_count),
                    show_edges=bool(surface_count) and not (view and view.control_net),
                )
        if view and view.control_net:
            _draw_control_net(
                plotter, component.mesh(f"net_{index}"), id(component), index
            )
        for name, actor in plotter.actors.items():
            if name in existing or not isinstance(actor, Actor):
                continue
            if str(name).endswith((":control-net", ":control-points")):
                continue
            mapper = actor.mapper
            if mapper is not None and mapper.scalar_visibility:
                continue
            actor.prop.color = geometry_color
            actor.prop.ambient = ambient
            actor.prop.diffuse = diffuse
            actor.prop.specular = specular
            actor.prop.specular_power = specular_power
            if (
                (view is None or view.surface_index is None)
                and surface_count > 1
                and str(name).endswith("surface-0")
            ):
                actor.prop.opacity = boundary_shell_opacity


def _draw_control_net(plotter, net, component_id: int, index: int) -> None:
    if net.n_lines:
        plotter.add_mesh(
            net,
            name=f"boundary:{component_id}:surface-{index}:control-net",
            color="#F2B84B",
            line_width=1.5,
            render_lines_as_tubes=True,
        )
    plotter.add_points(
        net.points,
        name=f"boundary:{component_id}:surface-{index}:control-points",
        color="#FFF1B8",
        point_size=4.5,
        render_points_as_spheres=True,
    )


def add_scene_layer(
    plotter: BasePlotter, mesh: pv.DataSet, layer: dict[str, Any], *, name: str
) -> None:
    """Render one independently styled mesh layer for history viewing and export."""
    if not mesh.n_points:
        return
    representation = layer["representation"]
    plotter.add_mesh(
        mesh,
        name=name,
        color=layer["color"],
        opacity=layer["opacity"],
        style="wireframe" if representation == "wireframe" else "surface",
        smooth_shading=representation == "surface",
        lighting=layer["lighting"] and representation == "surface",
        line_width=layer["line_width"],
        point_size=layer["point_size"],
    )
    if representation == "control-net":
        plotter.add_points(
            mesh.points,
            name=name + ":points",
            color=layer["color"],
            opacity=layer["opacity"],
            point_size=layer["point_size"],
            render_points_as_spheres=True,
        )


def add_deformation_mesh(plotter: BasePlotter, mesh: pv.DataSet, color: str) -> None:
    """Draw one archived deformation mesh.

    Args:
        plotter (BasePlotter): PyVista plotter receiving the scene; None creates a new plotter.
        mesh (pv.DataSet): Mesh used for geometric evaluation or visualization.
        color (str): Actor or annotation color accepted by PyVista.
    """
    plotter.add_mesh(
        mesh,
        color=color,
        opacity=1.0,
        show_edges=True,
        name="deformation-mesh",
    )


def finite_element_scene(
    controller: Any,
    result: Any,
    field: str | None,
    *,
    deformed: bool = True,
) -> tuple[dict[str, pv.DataSet], dict[str, np.ndarray]]:
    """Extract geometry and optional nodal contour values from one solved model.

    Args:
        controller: Loaded TorchFEA controller containing the assembly.
        result: Solved state, or None while editing an unsolved model.
        field: Contour field key; None requests geometry without field projection.
        deformed: Use solved coordinates instead of reference coordinates.

    Returns:
        Instance meshes and matching nodal arrays, keyed by instance name.
    """
    from ..ui.mesh import assembly_meshes
    from .fields import FiniteElementResults

    meshes = assembly_meshes(controller, result if deformed else None)
    values = {}
    if result is not None and field is not None:
        fields = FiniteElementResults(controller, result)
        descriptor = next(
            (item for item in fields.contour_fields if item.key == field), None
        )
        if descriptor is not None:
            values = fields.contour_values(descriptor)
    return meshes, values


def add_result_layers(
    plotter: BasePlotter,
    scene: list[
        tuple[str, dict[str, pv.DataSet], dict[str, np.ndarray], dict[str, Any]]
    ],
    field: str,
    *,
    colormap: str,
    text_color: str,
    nan_color: str,
    minimum_span: float,
) -> None:
    """Overlay load-case meshes with one common contour range and independent appearance."""
    import numpy as np

    finite = [
        array[np.isfinite(array)]
        for _, _, values, _ in scene
        for array in values.values()
        if np.isfinite(array).any()
    ]
    scalar_range = None
    if finite:
        lower, upper = min(a.min() for a in finite), max(a.max() for a in finite)
        scalar_range = (lower, max(upper, lower + minimum_span))
    scalar_bar_added = False
    for case, meshes, values, layer in scene:
        for name, mesh in meshes.items():
            if not mesh.n_points:
                continue
            kwargs = dict(
                name=case + "/" + name,
                color=layer["color"],
                opacity=layer["opacity"],
                lighting=layer["lighting"],
                line_width=layer["line_width"],
                point_size=layer["point_size"],
                show_edges=layer["edges"],
                smooth_shading=True,
            )
            if (
                name in values
                and len(values[name]) == mesh.n_points
                and np.isfinite(values[name]).any()
            ):
                mesh.point_data[field] = values[name]
                kwargs.pop("color")
                kwargs.update(
                    scalars=field,
                    cmap=colormap,
                    clim=scalar_range,
                    nan_color=nan_color,
                    show_scalar_bar=not scalar_bar_added,
                    scalar_bar_args={"title": field, "color": text_color},
                )
                scalar_bar_added = True
            plotter.add_mesh(mesh, **kwargs)


def camera_state(plotter: pv.Plotter) -> dict[str, Any]:
    """Capture the pose and zoom used to frame all iterations of an export."""
    camera = plotter.camera
    return {
        "position": [list(point) for point in plotter.camera_position],
        "parallel_projection": bool(camera.parallel_projection),
        "parallel_scale": camera.parallel_scale,
        "view_angle": camera.view_angle,
    }


def draw_history_scene(
    plotter: pv.Plotter,
    archive: OptimizationArchive,
    iteration: int,
    mode: str,
    target: dict[str, str],
    style: dict[str, Any],
) -> bool:
    """Draw the selected archive meshes. Return False for a missing deformation."""
    plotter.clear()
    configure_plotter(
        plotter,
        background=style["background"],
        light_intensity=style.get("light_intensity", 1.0),
    )
    if mode == "design":
        component = archive.design_view_component(
            target["category"], target["name"], iteration
        )
        views = {v.key: v for v in design_view_options(component)}
        view = views.get(target.get("view"))
        add_design_component(
            plotter,
            component,
            view=view,
            geometry_color=style["geometry_color"],
            ambient=style["mesh_ambient"],
            diffuse=style["mesh_diffuse"],
            specular=style["mesh_specular"],
            specular_power=style["mesh_specular_power"],
            boundary_shell_opacity=style["boundary_shell_opacity"],
            layers=style.get("design_layers")
            if target.get("view") == "layers"
            else None,
        )
    else:
        if target.get("layers") and style.get("case_layers"):
            from .archive import IterationModel, load_solved_model

            scene = []
            field = style.get("result_field")
            for key, layer in style["case_layers"].items():
                if not layer["visible"] or (
                    layer.get("case") is None and not layer.get("analysis")
                ):
                    continue
                if layer.get("analysis"):
                    if layer["iteration"] != iteration or not layer["result_path"]:
                        continue
                    model_path, result_path = layer["model_path"], layer["result_path"]
                else:
                    source = IterationModel(
                        str(archive.folder), iteration, layer["case"]
                    )
                    model_path, result_path = source.model_path, source.result_path
                if result_path is None:
                    continue
                from pathlib import Path

                if not Path(result_path).is_file():
                    continue
                controller, result = load_solved_model(model_path, result_path)
                meshes, values = finite_element_scene(
                    controller,
                    result,
                    field if layer["scalars"] else None,
                    deformed=style.get("deformed", True),
                )
                scene.append((key, meshes, values if layer["scalars"] else {}, layer))
            if not scene:
                return False
            add_result_layers(
                plotter,
                scene,
                field,
                colormap=style["result_colormap"],
                text_color=style["text_color"],
                nan_color=style["nan_color"],
                minimum_span=style["minimum_scalar_span"],
            )
        else:
            mesh = archive.deformation_mesh(target["case"], iteration)
            if mesh is None:
                return False
            add_deformation_mesh(plotter, mesh, style["deformation_color"])
    apply_mesh_style(
        plotter,
        ambient=style["mesh_ambient"],
        diffuse=style["mesh_diffuse"],
        specular=style["mesh_specular"],
        specular_power=style["mesh_specular_power"],
        smooth_shading=style.get("smooth_shading", True),
    )
    return True


def set_camera(plotter: pv.Plotter, camera: dict[str, Any]) -> None:
    """Apply a serialized camera position and projection to the render window.

    Args:
        plotter (pv.Plotter): PyVista plotter receiving the scene; None creates a new plotter.
        camera (dict[str, Any]): Camera state captured from the currently displayed viewport.
    """
    position = camera.get("position")
    if position:
        plotter.camera_position = tuple(
            tuple(float(value) for value in point) for point in position
        )
    active = plotter.camera
    active.SetParallelProjection(bool(camera.get("parallel_projection", False)))
    active.SetParallelScale(
        float(camera.get("parallel_scale", active.GetParallelScale()))
    )
    active.SetViewAngle(float(camera.get("view_angle", active.GetViewAngle())))
    plotter.reset_camera_clipping_range()


def history_frames(
    archive: OptimizationArchive,
    iterations: range,
    *,
    mode: str,
    target: dict[str, str],
    camera: dict[str, Any],
    window_size: tuple[int, int],
    style: dict[str, Any],
) -> Iterator[np.ndarray]:
    """Yield RGB frames; closing the iterator releases its render window.

    Args:
        archive (OptimizationArchive): Optimization archive supplying saved design and result
            states.
        iterations (range): Completed iteration indices included in the requested export.
        mode (str): Operation mode selecting the applicable computation or visualization path.
        target (dict[str, str]): Target interface or selection receiving the operation.
        camera (dict[str, Any]): Camera state captured from the currently displayed viewport.
        window_size (tuple[int, int]): Output image dimensions (width, height) in pixels.
        style (dict[str, Any]): Explicit colors, lighting, opacity, and material settings for
            rendering.

    Returns:
        Iterator[np.ndarray]: Yield RGB frames; closing the iterator releases its render window.
    """
    import pyvista as pv

    if mode not in {"design", "deformation"}:
        raise ValueError(f"Unsupported history GIF mode: {mode}")
    if mode == "deformation" and not target.get("case"):
        raise ValueError("Select a load case before exporting deformation history.")

    size = tuple(max(1, int(value)) for value in window_size)
    plotter = pv.Plotter(off_screen=True, window_size=size)
    plotter.hide_axes()

    def render_frame(iteration: int) -> np.ndarray | None:
        nonlocal camera
        if not draw_history_scene(plotter, archive, iteration, mode, target, style):
            return None
        if "direction" in camera:
            plotter.view_vector(camera["direction"], viewup=camera["up"], render=False)
            camera = {
                "position": plotter.camera_position,
                "parallel_scale": plotter.camera.parallel_scale,
                "parallel_projection": camera.get("parallel_projection", False),
            }
        set_camera(plotter, camera)
        plotter.render()
        return plotter.screenshot(return_img=True)

    try:
        if iterations and "direction" in camera:
            # Frame the preset on the preview iteration and keep that camera for the animation.
            last_frame = render_frame(iterations[-1])
            iterations = iterations[:-1]
        else:
            last_frame = None
        for iteration in iterations:
            frame = render_frame(iteration)
            if frame is not None:
                yield frame
        if last_frame is not None:
            yield last_frame
    finally:
        plotter.close()


def plot_density(
    plotter: pv.Plotter,
    grid: pv.DataSet,
    maximum: float,
    *,
    threshold: float = CONSTANT.KERNEL.VISUALIZATION.SIMP_DENSITY_THRESHOLD_RATIO,
    colormap: str = "viridis",
    show_scalar_bar: bool = True,
    color: str | None = None,
    opacity: float = 1.0,
    lighting: bool = True,
    show_edges: bool = False,
    line_width: float = 1.0,
    name: str | None = None,
) -> None:
    """Render a density field with the same controls in live views and history exports.

    Args:
        plotter (pv.Plotter): Plotter receiving the filtered material cells.
        grid (pv.DataSet): Unmodified density grid; density values use the maximum's units.
        maximum (float): Solid-material value corresponding to relative density one.
        threshold (float): Relative density cutoff in [0, 1]. A cell remains visible
            when at least one node reaches the cutoff; an empty selection adds no actor.
        colormap (str): Color map used for the density contours.
        show_scalar_bar (bool): Display the density color legend when contours are enabled.
        color (str | None): Uniform color, or None to show density contours.
        opacity (float): Material opacity in [0, 1].
        lighting (bool): Apply scene lighting to the material surface.
        show_edges (bool): Display the retained cells' mesh edges.
        line_width (float): Mesh-edge width in pixels.
        name (str | None): Stable actor identifier, or None for a plotter-generated name.
    """
    # Threshold to convert ImageData → UnstructuredGrid with all cells
    # preserved, so per-element opacity works (add_mesh on raw ImageData
    # only renders the outer surface).
    thresh = grid.threshold(
        value=threshold * maximum,
        scalars="density",
    )

    if thresh.n_cells > 0:
        plotter.add_mesh(
            thresh,
            name=name,
            scalars="density" if color is None else None,
            color=color,
            cmap=colormap,
            show_scalar_bar=show_scalar_bar and color is None,
            scalar_bar_args={
                "color": "black"
                if sum(plotter.background_color.float_rgb) > 1.5
                else "white",
            },
            show_edges=show_edges,
            line_width=line_width,
            opacity=opacity,
            lighting=lighting,
            clim=[0, maximum],
            smooth_shading=True,
        )
