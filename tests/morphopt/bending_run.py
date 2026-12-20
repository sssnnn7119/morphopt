"""Verify bending solves, checkpoint recovery and the native result files."""

import csv
import json
import os
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np
import pyvista as pv
import torchfea
from cpgeo import CPGEO

EXECUTABLE = "morphopt.exe" if os.name == "nt" else "morphopt"


def verify(root: Path, count: int, *, python_asset: bool = False) -> None:
    """Reopen every saved model, result and VTK scene independently.

    Args:
        root (Path): Run directory.
        count (int): Expected number of completed steps.
        python_asset (bool): Whether the task uses an archived Python objective.

    Returns:
        None. Raises on invalid states or inconsistent history.
    """
    log = root / "log"
    models = log / "femodel&results"
    assert all((root / name).is_dir() for name in ("cache", "scripts", "log"))
    assert not (root / "fea").exists()
    assert not (log / "params").exists()
    assert not any(log.rglob("*.jpg"))
    for name in ["morphopt.log", "torchfea.log"]:
        assert (log / name).stat().st_size > 0
    scripts = root / "scripts"
    expected = {"MAIN_SCRIPT_FOR_RESTART.morph", "morphopt"}
    if python_asset:
        expected.add("morphopt_assets")
    assert {path.name for path in scripts.iterdir()} == expected
    assert {path.name for path in (scripts / "morphopt").iterdir()} == {EXECUTABLE}
    text = (log / "morphopt.log").read_text(encoding="utf-8")
    assert (
        " | DEBUG   | morphopt.shapeopt.objectivefuncs.distancesurface | Distance Objective Function:"
        in text
    )
    assert (
        " | INFO    | morphopt.shapeopt.strategies | Shape update: tolerance=" in text
    )
    assert " | DEBUG   | morphopt.optcore.updaters | " in text
    assert "ShapeDerivative_0" in text and "| 10/10 " in text
    logged_changes = []
    accepted_changes = []
    for line in text.splitlines():
        if line.startswith("| 10/10 "):
            total, *terms = map(float, line.strip("|").split("|")[1:])
            assert len(terms) == 4 and np.isfinite(terms).all()
            assert abs(total - sum(terms)) <= 1e-5 * sum(map(abs, terms))
            logged_changes.append(terms[0])
        elif "physical_change=" in line:
            accepted_changes.append(float(line.split("physical_change=")[1].split()[0]))
    # Each solve ends on a log step. Its cached derivative must agree with the
    # independent evaluation of the accepted design before the next penalty update.
    np.testing.assert_allclose(logged_changes, accepted_changes, rtol=1e-5, atol=1e-10)
    cases = ["load_case_1", "load_case_2"]
    assert json.loads((models / "load_cases.json").read_text(encoding="utf-8")) == cases
    with (log / "history_record.csv").open(newline="", encoding="utf-8") as stream:
        rows = list(csv.DictReader(stream))
    assert len(rows) == count
    assert len(logged_changes) == sum(
        json.loads(row["optimizers"])["actuator"]["solves"] for row in rows
    )
    geometry = log / "geometry/actuator"
    updater = log / "geometryupdater/actuator"
    initial = CPGEO.load(geometry / "Surface-0_iter-0.npz").snapshot()
    fixed = initial.fixed_control_indices
    original = initial.control_points[fixed]
    for i, row in enumerate(rows, 1):
        assert int(row["iteration"]) == i
        assert set(json.loads(row["time"])) == {"init", "fea", "sens", "update"}
        stats = json.loads(row["optimizers"])["actuator"]
        assert stats["solves"] in (2, 3)
        assert stats["iterations"] == 10 * stats["solves"]
        assert list(stats["constraint_weights"]) == [
            "Fairness_0",
            "Distance_0",
            "Cylinder_0",
        ]
        phases = [
            f"Starting optimization step {i - 1}...",
            f"Creating FEA model for iteration {i - 1}...",
            f"Performing FEA for iteration {i - 1}...",
            f"Performing sensitivity analysis for iteration {i - 1}...",
            f"Updating surfaces for iteration {i - 1}...",
            f"Iteration: {i}\n",
            f"Loss: {float(row['objective']):.6f}",
            "Time Breakdown:",
            "  Total Time:",
        ]
        cursor = 0
        for phase in phases:
            cursor = text.index(phase, cursor) + len(phase)
        text = text[cursor:]
        model = torchfea.FEAController.load_model(
            models / f"femodel_{i}.tfea", devices=["cpu"]
        )
        assembly = model.initialize()
        assert len(assembly.get_instance("actuator-1").nodes) == int(row["num_nodes"])
        path = log / "views" / f"iteration_{i:06d}.vtm"
        archive = pv.read(path)
        scene = archive["Part"]["actuator"]["BoundaryPart"]
        mesh = archive["Displacement"]["actuator-1"]
        assert json.loads(
            (path.with_suffix("") / "load_cases.json").read_text(encoding="utf-8")
        ) == {case: ["actuator-1"] for case in cases}
        with np.load(models / f"design_gradient_{i}.npz") as gradients:
            assert set(gradients.files) == {
                "geometry/actuator",
                "feamodel/RP_1",
                "materials/material_1",
            }
            count = sum(scene[f"net_{j}"].n_points for j in range(2))
            assert gradients["geometry/actuator"].shape == (count, 3)
            assert gradients["feamodel/RP_1"].shape == (3,)
            assert gradients["materials/material_1"].shape == (2,)
            assert all(np.isfinite(block).all() for block in gradients.values())
            assert np.linalg.norm(gradients["geometry/actuator"]) > 0
            assert np.linalg.norm(gradients["materials/material_1"]) > 0
        angles = []
        for case in cases:
            result = torchfea.StaticResult.load(models / f"result_{case}_iter_{i}.tres")
            assert result.converged and result.name == case
            assembly.apply(None, result.work_condition)
            begin, _ = assembly.get_rgc_slice("RP_1")
            angles.append(assembly.gc_to_rgc(result.gc)[begin + 4].item())
            assert np.isfinite(mesh[f"U_{case}"]).all()
            assert np.linalg.norm(mesh[f"U_{case}"]) > 0
        np.testing.assert_allclose(
            float(row["objective"]), angles[1] - angles[0], atol=1e-10
        )
        metrics = json.loads(row["metrics"])
        terms = [angles[1] - angles[0]] if python_asset else [-angles[0], angles[1]]
        assert list(metrics) == [f"objective_{i}" for i in range(len(terms))]
        np.testing.assert_allclose(list(metrics.values()), terms, atol=1e-10)
        state = json.loads(
            (updater / "update_strategy" / f"adaptive_weights_{i}.json").read_text(
                encoding="utf-8"
            )
        )
        assert state["started"] and state["design_gradient_norm"] > 0
        with np.load(updater / f"step_length_{i}.npz") as limits:
            for j in range(2):
                surface = CPGEO.load(geometry / f"Surface-{j}_iter-{i}.npz").snapshot()
                controls = surface.control_points
                a, b, k = surface.correspondence.T
                transforms = surface.transforms
                assert surface.generators.shape == (2, 3, 4)
                assert transforms.shape[1:] == (3, 4)
                for generator in surface.generators:
                    assert any(np.allclose(generator, m) for m in transforms)
                if j == 0:
                    np.testing.assert_array_equal(surface.fixed_control_indices, fixed)
                    np.testing.assert_allclose(controls[fixed], original, atol=1e-10)
                target = (
                    np.einsum("nij,nj->ni", transforms[k, :, :3], controls[a])
                    + transforms[k, :, 3]
                )
                np.testing.assert_allclose(controls[b], target, atol=1e-9)
                assert scene[f"surface_{j}"].n_cells > 0
                before = scene[f"net_{j}"].points
                assert len(before) == len(controls)
                movement = np.linalg.norm(controls - before, axis=1)
                assert np.all(movement <= limits[f"arr_{j}"] + 1e-9)
                assert movement.max() > 1e-6


def run(
    binary: str, source: Path, folder: Path, cuda_device: str | None = None
) -> None:
    """Run a native solve without Python or exercise Python objective recovery.

    Args:
        binary (str): Built executable.
        source (Path): Full example task.
        folder (Path): Temporary result parent.
        cuda_device: Run both independent load cases concurrently on this GPU.

    Returns:
        None. Verifies the completed artifact tree.
    """
    task = json.loads(source.read_text(encoding="utf-8"))
    nodes = {node["kind"]: node for node in task["root"]["children"]}
    part = nodes["geometry"]["children"][0]
    part["params"]["fea_seed_size"] = 2
    for item in part["children"]:
        if item["kind"] == "surface":
            item["params"]["seed_size"] = 2
    nodes["updater"]["params"]["geometry"][0]["max_step_iter"] = 10
    variables = nodes["objective"]["params"]["objective_function"]["variables"]
    path = folder / "bending.morph"
    native = "objective" not in variables
    command = [
        binary,
        "run",
        str(path),
        "--iterations",
        "1" if native else "3",
        "--device",
        cuda_device or "cpu",
    ]
    if cuda_device:
        # Both workers must enter the first material evaluation in a fresh process.
        command.extend(["--solver-devices", f"{cuda_device},{cuda_device}"])
    command.append("--output")
    if native:
        path.write_text(json.dumps(task))
        env = dict(os.environ, MORPHOPT_PYTHON="/missing/python")
        # Windows also searches PATH for native DLLs.
        if os.name != "nt":
            env["PATH"] = "/missing"
        subprocess.run([*command, str(folder)], env=env, check=True)
        root = next(folder.glob(task["label"] + "_T*"))
        if cuda_device:
            log = (root / "log/torchfea.log").read_text(encoding="utf-8")
            for worker in (1, 2):
                assert (
                    f"worker={worker} device={cuda_device}] finished converged=yes"
                    in log
                )
        verify(root, 1)
        # The first displayed iteration uses the two surfaces before the first update.
        for index in range(2):
            checkpoint = root / f"log/geometry/actuator/Surface-{index}_iter-0.npz"
            output = folder / f"surface_{index}.step"
            subprocess.run([binary, "step", checkpoint, output], check=True)
            assert b"MANIFOLD_SOLID_BREP" in output.read_bytes()
        return
    variable = variables["objective"]
    marker = folder / "fail_once"
    pids = folder / "python_pids"
    exited = folder / "python_exited"
    script = folder / "functions" / variable["file"]
    script.parent.mkdir()
    code = (
        f"import atexit, os\nfrom pathlib import Path\nmarker=Path({str(marker)!r})\n"
        "if marker.exists():\n    marker.unlink()\n    raise RuntimeError('test transient failure')\n"
        f"with Path({str(pids)!r}).open('a') as stream:\n    print(os.getpid(), file=stream)\n"
        f"atexit.register(Path({str(exited)!r}).write_text, str(os.getpid()))\n"
        + (source.parent / variable["file"]).read_text(encoding="utf-8")
        + f"\nassert Path(torchfea.__file__).samefile({torchfea.__file__!r})\n"
    )
    script.write_text(code, encoding="utf-8")
    variable["file"] = str(script.relative_to(folder))
    path.write_text(json.dumps(task))
    marker.touch()
    failure = subprocess.run(
        [*command, str(folder / "initial_failure")],
        capture_output=True,
        encoding="utf-8",
        check=False,
    )
    assert failure.returncode != 0 and "test transient failure" in failure.stderr
    # The same interpreter must remain alive across the former step-two process boundary.
    subprocess.run([*command, str(folder)], check=True)
    first, second, third = pids.read_text(encoding="utf-8").splitlines()
    assert first == second == third == exited.read_text(encoding="utf-8")
    root = next(folder.glob(task["label"] + "_T*"))
    # The original task stays editable. Resume must use the exact code from launch.
    assert json.loads(path.read_text(encoding="utf-8")) == task
    assert script.read_text(encoding="utf-8") == code
    archive = json.loads(
        (root / "scripts/MAIN_SCRIPT_FOR_RESTART.morph").read_text(encoding="utf-8")
    )
    variable["file"] = f"morphopt_assets/{script.name}"
    assert archive == task
    assert (root / "scripts" / variable["file"]).read_bytes() == script.read_bytes()
    script.unlink()
    root = root.rename(folder / "moved run")
    checkpoint = (root / "log/history_record.csv").read_bytes()
    # Resume from files rewritten by the public CPGEO API.
    for index in range(2):
        surface_path = root / f"log/geometry/actuator/Surface-{index}_iter-3.npz"
        model = CPGEO.load(surface_path)
        saved = folder / surface_path.name
        model.save(saved)
        with np.load(surface_path) as native, np.load(saved) as exported:
            assert set(native.files) == set(exported.files)
            for name in native.files:
                np.testing.assert_array_equal(native[name], exported[name], strict=True)
        saved.replace(surface_path)
    marker.touch()
    resume = [
        str(root / "scripts/morphopt" / EXECUTABLE),
        "resume",
        str(root),
        "--device",
        "cpu",
        "--iterations",
        "1",
    ]
    failure = subprocess.run(resume, capture_output=True, encoding="utf-8", check=False)
    assert failure.returncode != 0 and "test transient failure" in failure.stderr
    assert (root / "log/history_record.csv").read_bytes() == checkpoint
    subprocess.run(resume, check=True)
    assert (root / "log/history_record.csv").read_bytes().startswith(checkpoint)
    assert "test transient failure" in (root / "log/morphopt.log").read_text(
        encoding="utf-8"
    )
    _, _, _, fourth = pids.read_text(encoding="utf-8").splitlines()
    assert fourth != first and fourth == exited.read_text(encoding="utf-8")
    verify(root, 4, python_asset=True)


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        run(sys.argv[1], Path(sys.argv[2]), Path(directory), *sys.argv[3:])
