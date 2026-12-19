from __future__ import annotations

import base64
import json
import shutil
import time
from pathlib import Path

import pytest
from morphopt.ui import launcher
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.application.runs import (
    OptimizationRunSession,
    RunSource,
    RunSourceKind,
)
from morphopt.ui.codegen.assets import PYTHON_ASSET_DIRECTORY
from morphopt.ui.codegen.generator import generate_source
from morphopt.ui.model.node_types.parts import (
    BoundaryPartNode,
    CADPartNode,
    INPPartNode,
)
from morphopt.ui.model.node_types.surfaces import MeshSurfaceNode
from morphopt.ui.model.problem import CADOperationNode


def test_python_export_copies_stl_inp_and_step_assets_without_changing_morph_data(
    tmp_path,
):
    stl_source = tmp_path / "shape.stl"
    inp_source = tmp_path / "mesh.inp"
    step_content = (
        b"ISO-10303-21;\nHEADER;\nENDSEC;\nDATA;\nENDSEC;\nEND-ISO-10303-21;\n"
    )
    stl_content = b"solid shape\nendsolid shape\n"
    inp_content = b"*Part, name=mesh\n*End Part\n"
    stl_source.write_bytes(stl_content)
    inp_source.write_bytes(inp_content)

    problem = ProblemLibrary.create_blank()
    boundary = BoundaryPartNode(name="boundary")
    stl_surface = MeshSurfaceNode(name="stl_surface", path_stl=str(stl_source))
    boundary.add_surface(stl_surface)
    problem.add_part(boundary)

    inp_part = INPPartNode(
        name="inp_part", mesh_file=str(inp_source), inp_part_name="mesh"
    )
    problem.add_part(inp_part)

    cad_part = CADPartNode(name="cad_part")
    problem.add_part(cad_part)
    step = CADOperationNode.create("StepImport", operation_id="step_import")
    step.filename = "model.step"
    step.data = base64.b64encode(step_content).decode("ascii")
    problem.add_cad_operation(cad_part, step)

    original_morph = problem.to_dict()
    output = tmp_path / "export" / "model.py"
    ProblemLibrary.export_python(problem, output)

    asset_directory = output.parent / PYTHON_ASSET_DIRECTORY
    assets = list(asset_directory.iterdir())
    contents = {path.read_bytes() for path in assets}
    assert contents == {stl_content, inp_content, step_content}
    assert {path.name for path in assets} == {"shape.stl", "mesh.inp", "model.step"}

    source = output.read_text(encoding="utf-8")
    compile(source, str(output), "exec")
    assert "morphopt.run(task" in source
    document = json.loads(output.with_suffix(".morph").read_text())
    assert "StepImport" in str(document)
    assert str(tmp_path) not in str(document)
    assert problem.to_dict() == original_morph
    assert json.loads(generate_source(problem)) == original_morph
    restored = ProblemLibrary.load(output.with_suffix(".morph"))
    assert restored.parts()[-1].operations[0].data == step.data


def test_python_export_bundle_uses_folder_name_for_script_and_assets(tmp_path):
    source = tmp_path / "input.step"
    content = b"ISO-10303-21;\nDATA;\nENDSEC;\nEND-ISO-10303-21;\n"
    source.write_bytes(content)

    problem = ProblemLibrary.create_blank()
    cad_part = CADPartNode(name="cad_part")
    problem.add_part(cad_part)
    step = CADOperationNode.create("StepImport", operation_id="step_import")
    step.filename = source.name
    step.data = base64.b64encode(content).decode("ascii")
    problem.add_cad_operation(cad_part, step)

    folder = tmp_path / "Bracket Study"
    script = Path(ProblemLibrary.export_python_bundle(problem, folder))

    assert script == folder / "Bracket Study.py"
    assert script.is_file()
    assert (folder / PYTHON_ASSET_DIRECTORY / source.name).read_bytes() == content


def test_reexported_bundle_preserves_distinct_same_name_assets_and_can_be_moved(
    tmp_path,
):
    first = tmp_path / "first" / "mesh.inp"
    second = tmp_path / "second" / "mesh.inp"
    first.parent.mkdir()
    second.parent.mkdir()
    first.write_bytes(b"first mesh")
    second.write_bytes(b"second mesh")
    problem = ProblemLibrary.create_blank()
    for name, path in (("first", first), ("second", second)):
        problem.add_part(INPPartNode(name=name, mesh_file=str(path)))

    folder = tmp_path / "bundle"
    script = Path(ProblemLibrary.export_python_bundle(problem, folder))
    first.write_bytes(b"updated first mesh")
    ProblemLibrary.export_python_bundle(problem, folder)
    source = script.read_text()
    assert "morphopt.run(task" in source

    relocated = tmp_path / "relocated"
    shutil.move(folder, relocated)
    first.unlink()
    second.unlink()
    restored = ProblemLibrary.load(relocated / script.with_suffix(".morph").name)
    assert [Path(part.mesh_file).read_bytes() for part in restored.parts()] == [
        b"updated first mesh",
        b"second mesh",
    ]
    assert (
        not str(tmp_path) in (relocated / script.with_suffix(".morph").name).read_text()
    )


def test_objective_scripts_follow_the_bundle_and_archive(tmp_path, monkeypatch):
    """Run unsaved edits, move the exported files, then resume a real native checkpoint."""
    example = (
        Path(__file__).resolve().parents[2]
        / "example"
        / "03_bending_actuator_python.morph"
    )
    model = ProblemLibrary.load(example)
    source = model.objective.objective_function["variables"]["objective"]["file"]
    script = Path(ProblemLibrary.export_python_bundle(model, tmp_path / "portable"))
    folder = script.parent.rename(tmp_path / "moved bundle")
    task = folder / script.with_suffix(".morph").name
    definition = json.loads(task.read_text())
    assert source not in str(definition)
    assert (folder / "morphopt_assets" / "bending_objective.py").read_bytes() == Path(
        source
    ).read_bytes()
    model = ProblemLibrary.load(task)
    model.label = "unsaved_label"
    model.result_folder = str(tmp_path / "test results")
    model.parts()[0].fea_seed_size = 2
    for surface in model.surfaces():
        surface.seed_size = 2
    model.updater.geometry[0]["max_step_iter"] = 3
    monkeypatch.setattr(launcher, "UI_RUN_DIR", str(tmp_path / "working dir"))
    session = OptimizationRunSession()

    def complete():
        output = []
        session.stream_output(lambda _, line: output.append(line))
        try:
            deadline = time.monotonic() + 90
            while time.monotonic() < deadline:
                progress = session.poll()
                if progress.finished:
                    assert progress.exit_code == 0, "".join(output)
                    return progress
                time.sleep(0.05)
            pytest.fail("Timed out waiting for native CLI")
        finally:
            session.stop()

    session.start_definition(model, iterations=1)
    first = complete()
    assert first.iteration == 1
    root = Path(first.folder)
    assert root.name.startswith(model.label + "_T")
    assert (root / "scripts/morphopt_assets/bending_objective.py").is_file()
    assert (root / "log/views/iteration_000001.vtm").is_file()
    assert launcher.parse_run_options(first.folder) == ("cpu", ["cpu"])
    shutil.move(folder, tmp_path / "new location")
    session.select_source(RunSource(RunSourceKind.CONTINUE, first.folder))
    session.start_selected(
        1, device="cpu", solver_devices=["cpu"], iterations=1, keep_original=True
    )
    second = complete()
    assert second.folder != first.folder
    assert second.iteration == 2
    assert not (root / "log/views/iteration_000002.vtm").exists()
