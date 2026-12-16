"""Mesh-set data belongs to kernel Parts and follows their mesh lifecycle."""

from pathlib import Path

import numpy as np
import pytest
import torch
import torchfea
import torchfea_cad

from morphopt import BasePart, BoxPart, CADPart, FixedPart, INPPart


REFERENCE = Path(__file__).resolve().parents[2] / "scripts/docs/assets/reference-box.inp"


@pytest.mark.parametrize("suffix", ["", "/"])
def test_params_save_creates_its_screenshot_directory(tmp_path, monkeypatch, suffix):
    import pyvista as pv
    from PIL import Image
    from morphopt import FEAParams, GeometryParams, MaterialsParams, Params
    from morphopt.constants import CONSTANT

    params = Params(GeometryParams(), FEAParams(), MaterialsParams())
    monkeypatch.setattr(params, "plot", lambda plotter: plotter.add_mesh(pv.Cube()))
    monkeypatch.setattr(CONSTANT.KERNEL.VISUALIZATION, "WINDOW_SIZE", (160, 120))
    root = tmp_path / "new-run" / "log"
    params.save(str(root) + suffix, iteration=1)
    image = root / "params" / "1.jpg"
    with Image.open(image) as saved:
        assert saved.size == (160, 120)
    # A later save also owns directory creation, independently of startup.
    image.unlink()
    image.parent.rmdir()
    params.save(str(root) + suffix, iteration=2)
    assert (root / "params" / "2.jpg").is_file()


def test_params_save_closes_plotter_when_screenshot_fails(tmp_path, monkeypatch):
    import pyvista as pv
    from morphopt import FEAParams, GeometryParams, MaterialsParams, Params

    params = Params(GeometryParams(), FEAParams(), MaterialsParams())
    plotter = pv.Plotter(off_screen=True)
    monkeypatch.setattr(pv, "Plotter", lambda **kwargs: plotter)
    monkeypatch.setattr(params, "plot", lambda plotter: plotter.add_mesh(pv.Cube()))

    def fail(*args, **kwargs):
        raise OSError("screenshot write failed")

    monkeypatch.setattr(plotter, "screenshot", fail)
    with pytest.raises(OSError, match="screenshot write failed"):
        params.save(str(tmp_path), iteration=1)
    assert plotter._closed


def test_box_build_caches_actual_sets_and_rebuilds_after_dimensions_change():
    part = BoxPart(part_name="body", length=2, height=2, depth=2, mesh_size=1, mesh_order=1)
    mesh = part.get_part()
    assert part.node_sets is mesh.node_sets
    assert part.element_sets.keys() == mesh.elements.keys()
    assert part.surface_sets is mesh.surfaces
    assert part.surface_sets["surface_zmax"] is mesh.surfaces["surface_zmax"]
    assert part.get_part() is mesh
    part.length = 4
    new_mesh = part.get_part()
    assert new_mesh is not mesh
    assert part.node_sets is new_mesh.node_sets
    assert new_mesh.parameters.nodes[part.node_sets["nodes_xmax"], 0].unique().tolist() == [4]
    part.clear_mesh_cache()
    assert part._part is None
    assert part.node_sets is part.get_part().node_sets


def test_inp_caches_imported_element_sets_and_refreshes_a_replaced_file(tmp_path):
    path = tmp_path / "body.inp"
    path.write_bytes(REFERENCE.read_bytes())
    part = INPPart(str(path), part_name="body")
    mesh = part.get_part()
    assert part.node_sets is mesh.node_sets
    assert "extern" in part.surface_sets
    np.testing.assert_array_equal(part.element_sets["C3D8"], [0])
    assert part.get_part() is mesh
    path.write_text(path.read_text().replace("nodes_xmin", "clamped_end"))
    rebuilt = part.get_part()
    assert rebuilt is not mesh
    assert "clamped_end" in part.node_sets
    assert "nodes_xmin" not in part.node_sets
    assert part.element_sets.keys() == rebuilt.elements.keys()


def test_variable_custom_part_does_not_cache_meshes_or_indices():
    class VariablePart(BasePart):
        generation = 0

        def build_part(self, path_result=None, pools=None):
            self.generation += 1
            mesh = torchfea.part.PartDefinition(
                torchfea.part.PartParameters(torch.zeros((self.generation, 3)))
            )
            mesh.add_node_set(np.arange(self.generation), f"nodes_{self.generation}")
            return mesh

    part = VariablePart(part_name="changing")
    first = part.get_part()
    second = part.get_part()
    assert first is not second
    assert tuple(second.node_sets) == ("nodes_2",)
    assert not isinstance(part, FixedPart)
    assert "_part" not in vars(part)
    for key in ("node_sets", "surface_sets", "element_sets"):
        assert not hasattr(part, key)


def test_boundary_set_names_come_from_geometry_without_meshing(monkeypatch):
    from morphopt import BoundaryPart, OffsetBoundaryPart

    def forbid_mesh(*args, **kwargs):
        pytest.fail("Describing a boundary selection must not build or cache FE indices")

    for part in (BoundaryPart(), OffsetBoundaryPart()):
        part.add_surface_interface(BoundaryPart.BSP.initialize_cylinder(r0=4, length=12, seed_size=1))
        part.add_surface_interface(BoundaryPart.BSP.initialize_cylinder(r0=2, length=8, seed_size=1))
        monkeypatch.setattr(part, "build_part", forbid_mesh)
        assert "surface_0_All" in part.surface_set_names
        assert "surface_1_All" in part.surface_set_names
        assert "surface_0_Bottom" in part.node_set_names
        assert not isinstance(part, FixedPart)
        assert "_part" not in vars(part)
        assert not hasattr(part, "node_sets")
        assert not hasattr(part, "surface_sets")
        if isinstance(part, OffsetBoundaryPart):
            assert "surface_1_offset" in part.surface_set_names


def test_cad_properties_reuse_the_mesh_and_follow_operation_changes():
    class Housing(CADPart):
        def define_operations(self):
            self.add_operation(torchfea_cad.Box(id="box", x=0, y=0, z=0, dx=2, dy=2, dz=2))

    part = Housing(part_name="housing", mesh_size=1, mesh_order=1)
    part.initialize()
    first = part.get_part()
    assert part.surface_sets is first.surfaces
    assert part.node_sets is first.node_sets
    part.operations[0].dx = 3
    second = part.get_part()
    assert first is not second
    assert part.surface_sets is second.surfaces
    assert part.node_sets is second.node_sets


def test_cad_conversion_derives_shell_orientation_and_exports_step(tmp_path):
    class HollowBox(CADPart):
        def define_operations(self):
            self.add_operation(torchfea_cad.Box(id="outer", x=0, y=0, z=0, dx=6, dy=6, dz=6))
            self.add_operation(torchfea_cad.Box(id="cavity", x=2, y=2, z=2, dx=2, dy=2, dz=2))
            self.add_operation(torchfea_cad.Cut(id="cut", object_id="outer", tool_id="cavity"))

    part = HollowBox(part_name="hollow_box")
    part.initialize()
    boundary = part.to_boundary_part(tmp_path / "assets")
    assert [surface.flip for surface in boundary.surface_interfaces()] == [False, True]
    boundary.export(tmp_path)
    for index in range(2):
        assert (tmp_path / f"surface_{index}.stp").is_file()
        assert (tmp_path / f"surface_{index}.brep.json").is_file()


def test_cad_mesh_uses_history_mesh_size(monkeypatch):
    part = CADPart(mesh_size=2.0, mesh_order=1, part_name="body")
    history = torchfea_cad.CADHistory(operations=[], mesh_size=0.75)
    captured = {}
    from torchfea_cad.mesh import MeshData
    expected = MeshData(np.zeros((4,3)), np.array([[0,1,2,3]]))

    def mesh(mesh_size):
        captured["mesh_size"] = mesh_size
        return expected

    monkeypatch.setattr(history, "mesh_data", mesh)
    np.testing.assert_array_equal(part.mesh_geometry(history).elements["C3D4"].elems, expected.connectivity)
    assert captured["mesh_size"] == 0.75


def test_custom_fixed_part_reuses_one_mesh_and_exposes_its_live_sets():
    class ImportedPart(FixedPart):
        builds = 0

        def build_part(self, path_result=None, pools=None):
            self.builds += 1
            return torchfea.part.PartDefinition(torchfea.part.PartParameters(torch.zeros((1, 3))))

    part = ImportedPart(part_name="custom")
    mesh = part.get_part()
    mesh.add_node_set([0], "added_after_build")
    assert part.node_sets is mesh.node_sets
    assert "added_after_build" in part.node_set_names
    assert part.surface_sets is mesh.surfaces
    assert part.element_sets.keys() == mesh.elements.keys()
    assert part.builds == 1
    part.part_name = "renamed"
    assert part._part is None
    assert part.get_part() is not mesh
    assert part.builds == 2
    part.initialize()
    assert part._part is None
    part.get_part()
    assert part.builds == 3


def test_concrete_fixed_parts_share_the_fixed_base():
    from morphopt import GeometryParams

    assert GeometryParams.FixedPart is FixedPart
    for cls in (BoxPart, CADPart, INPPart):
        assert issubclass(cls, FixedPart)
