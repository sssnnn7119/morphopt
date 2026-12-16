"""Mesh queries shared by geometry construction, preview and postprocessing."""

from copy import copy

import numpy as np
import pyvista as pv
import torch
import torchfea


def mesh_controller(part: torchfea.part.PartDefinition) -> torchfea.FEAController:
    """Create a standalone mesh view before assigning physical materials.

    Args:
        part (torchfea.part.PartDefinition): Editable mesh definition to inspect.

    Returns:
        torchfea.FEAController: Isolated controller with neutral elastic blocks required by
            the kernel.
    """
    mesh = copy(part)
    mesh.elements = {}
    for name, block in part.elements.items():
        mesh.add_element(
            type(block)(
                block.elems,
                torchfea.materials.LinearElasticDefinition(
                    torchfea.materials.LinearElasticParameters(1.0, 0.3)
                ),
            ),
            name,
        )
    definition = torchfea.assembly.AssemblyDefinition()
    definition.add_part(mesh, "mesh")
    definition.add_instance(torchfea.assembly.InstanceDefinition("mesh"), "mesh")
    return torchfea.FEAController(definition)


def surface_mesh(part: torchfea.part.Part, nodes: torch.Tensor, surface: str) -> pv.PolyData:
    """Build a triangle mesh using the supplied nodal coordinates.

    Args:
        part (torchfea.part.Part): Working part with native surface connectivity.
        nodes (torch.Tensor): Reference or deformed coordinates of shape (N, 3).
        surface (str): Registered surface name or part_extern.

    Returns:
        pv.PolyData: Surface mesh retaining the original node numbering.
    """
    triangles = part.get_surface(surface).get_triangle_mesh().detach().cpu().numpy()
    return pv.PolyData(
        nodes.detach().cpu().numpy(), np.column_stack((np.full(len(triangles), 3), triangles))
    )


def preview_mesh(model: torchfea.part.PartDefinition, surface: str | None = None) -> pv.PolyData:
    """Resolve the display surface of an unassembled part.

    Args:
        model (torchfea.part.PartDefinition): Editable part definition.
        surface (str | None): Selected surface, or None for the part exterior.

    Returns:
        pv.PolyData: Preview mesh including generated quadratic nodes.
    """
    part = mesh_controller(model).initialize().get_part("mesh")
    name = surface or getattr(model, "exterior_surface", None) or "part_extern"
    if name == "extern" and name not in model.surfaces:
        name = "part_extern"
    return surface_mesh(part, part.get_reference_nodes(), name)


def assembly_meshes(
    controller: torchfea.FEAController, result: torchfea.solver.StaticResult | None = None
) -> dict[str, pv.PolyData]:
    """Extract the exterior of each assembly instance.

    Args:
        controller (torchfea.FEAController): Initialized or solved controller.
        result (torchfea.solver.StaticResult | None): Optional solution supplying the nodal
            displacements.

    Returns:
        dict[str, pv.PolyData]: Reference or deformed surfaces indexed by instance name.
    """
    assembly = controller.assembly
    assembly.prepare()
    if result is not None:
        assembly.apply(None, result.work_condition)
    rgc = assembly.gc_to_rgc(result.gc.to(assembly.device)) if result is not None else None
    meshes = {}
    for name, instance in controller.definition.instances.items():
        part = assembly.get_part(instance.part_name)
        nodes = assembly.get_instance(name).nodes
        if rgc is not None:
            start, end = assembly.get_rgc_slice(name)
            nodes = nodes + rgc[start:end].reshape(-1, 3)
        meshes[name] = surface_mesh(part, nodes, "part_extern")
    return meshes


def expand_quadratic(
    part: torchfea.part.PartDefinition,
) -> tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
    """Materialize native midside nodes before projecting them onto NURBS faces.

    Args:
        part (torchfea.part.PartDefinition): Linear tetrahedron and wedge blocks marked for
            quadratic promotion.

    Returns:
        tuple[torch.Tensor, torch.Tensor, torch.Tensor]: Endpoint and midpoint index vectors
            used to update the expanded mesh.
    """
    mesh = mesh_controller(part).initialize().get_part("mesh")
    # Local midpoint columns follow the Abaqus C3D10 / C3D15 edge order.
    edges = {
        4: [(0, 1), (1, 2), (0, 2), (0, 3), (1, 3), (2, 3)],
        6: [(0, 1), (1, 2), (0, 2), (3, 4), (4, 5), (3, 5), (0, 3), (1, 4), (2, 5)],
    }
    endpoints = []
    for name, block in part.elements.items():
        expanded = mesh.get_element(name).definition.elems
        corners = block.elems.shape[1]
        for col, (i, j) in enumerate(edges[corners], corners):
            endpoints.append(expanded[:, [i, j, col]])
        part.elements[name] = {
            4: torchfea.elements.C3D10Definition,
            6: torchfea.elements.C3D15Definition,
        }[corners](expanded)
    nodes = mesh.get_reference_nodes()
    mapping = torch.empty((len(nodes), 2), dtype=torch.long, device="cpu")
    rows = torch.cat(endpoints)
    mapping[rows[:, 2]] = rows[:, :2]
    mid = torch.arange(len(part.parameters.nodes), len(nodes), device="cpu")
    a, b = mapping[mid].T
    mask = torch.zeros(len(nodes), dtype=torch.bool, device="cpu")
    for name, ids in part.node_sets.items():
        mask.zero_()
        mask[ids] = True
        part.node_sets[name] = torch.cat((ids, mid[mask[a] & mask[b]]))
    part.parameters = torchfea.part.PartParameters(nodes)
    part.order = 1  # Already explicit quadratic connectivity.
    return a, b, mid
