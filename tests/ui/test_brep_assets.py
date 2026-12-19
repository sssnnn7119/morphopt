"""Cross-check native CAD history, fixed boundaries, and named selections."""

import base64
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.application.cad import (
    cad_brep_records_from_node,
    convert_cad_to_boundary,
    export_cad_step,
    save_boundary_assets,
)
from morphopt.ui.application.part_mesh import build_part_mesh
from morphopt.ui.model.node_types.parts import CADPartNode
from morphopt.ui.model.problem import CADOperationNode


def test_step_roundtrip_preserves_face_sets(tmp_path):
    problem = ProblemLibrary.create_blank()
    part = CADPartNode(name="block", mesh_size=1)
    part.add_child(CADOperationNode.create("Box", "solid", dx=4, dy=3, dz=2))
    path = tmp_path / "cube.step"
    export_cad_step(part, path, problem)
    imported = CADPartNode(name="imported", mesh_size=1)
    imported.add_child(
        CADOperationNode.create(
            "StepImport",
            "import",
            filename=path.name,
            data=base64.b64encode(path.read_bytes()).decode("ascii"),
        )
    )
    problem.add_part(imported)
    definitions = cad_brep_records_from_node(imported, problem)
    assert len(definitions) == 6
    model = build_part_mesh(imported, problem)
    for index, definition in enumerate(definitions):
        face = f"face_{index}"
        assert face in model.surfaces
        actual = model.parameters.nodes[model.node_sets[f"{face}_nodes"]].numpy()
        preview = definition["points"][np.unique(definition["triangles"])]
        np.testing.assert_allclose(preview.min(axis=0), actual.min(axis=0), atol=1e-6)
        np.testing.assert_allclose(preview.max(axis=0), actual.max(axis=0), atol=1e-6)


def test_converted_cad_assets_survive_worker_cleanup(tmp_path):
    problem = ProblemLibrary.create_blank()
    part = CADPartNode(name="body", mesh_size=0.4)
    part.instances[0].translation = [1.0, 2.0, 3.0]
    part.add_child(CADOperationNode.create("Box", "block", dx=4, dy=3, dz=2))
    part.add_child(CADOperationNode.create("Sphere", "void", x=1, y=1, z=1, radius=0.5))
    part.add_child(
        CADOperationNode.create("Cut", "result", object_id="block", tool_id="void")
    )
    problem.add_part(part)
    with TemporaryDirectory() as folder:
        replacement = convert_cad_to_boundary(part, problem, folder)
        save_boundary_assets(replacement, tmp_path)
        problem.replace_part(part, replacement)
    assert replacement.instances == part.instances
    assert len(replacement.surfaces) == 2
    for surface in replacement.surfaces:
        assert surface.type == "mesh_surface"
        assert not surface.is_updatable
        assert Path(surface.path_stl).is_file()
    mesh = build_part_mesh(replacement, problem)
    assert {"surface_0_All", "surface_1_All"} <= mesh.surfaces.keys()
