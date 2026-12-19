"""Exercise periodic cylinder projection, SR1 restoration and checkpoint selection."""

import csv
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np
import pyvista as pv


def run(binary: str, template: Path, folder: Path) -> None:
    """Solve and resume a B-spline design on CPU.

    Args:
        binary (str): MorphOpt executable.
        template (Path): Bending actuator definition.
        folder (Path): Isolated run directory.

    Returns:
        None. Verifies the material, history and surface data on disk.
    """
    task = json.loads(template.read_text(encoding="utf-8"))
    nodes = {node["kind"]: node for node in task["root"]["children"]}
    part = nodes["geometry"]["children"][0]
    part["params"]["fea_seed_size"] = 2.0
    for child in part["children"]:
        if child["kind"] == "surface":
            child["params"].update(type="bsp_cylinder", degree=3, seed_size=2.0)
    update = nodes["updater"]["params"]["geometry"][0]
    update["max_step_iter"] = 4
    update["update_strategy"] = {"type": "SensitivityShapeUpdate", "params": {}}
    update["objective_functions"] = [
        {"type": "QuadraticShapeDerivative", "params": {"memory_size": 3}}
    ]
    for rule in update["symmetry_constraints"]:
        rule["type"] = "BspMirror"
    path = folder / "bsp.morph"
    path.write_text(json.dumps(task))
    args = ["--device", "cpu", "--iterations", "1"]
    subprocess.run([binary, "run", path, "--output", folder, *args], check=True)
    (root,) = folder.glob("*_T*")
    subprocess.run([binary, "resume", root, *args], check=True)
    log = root / "log"
    rows = list(
        csv.DictReader(
            (log / "history_record.csv").read_text(encoding="utf-8").splitlines()
        )
    )
    assert [row["iteration"] for row in rows] == ["1", "2"]
    assert np.isfinite([float(row["objective"]) for row in rows]).all()
    state = log / "geometryupdater/actuator/objectives/QuadraticShapeDerivative_0"
    with np.load(state / "surrogate_2.npz") as archive:
        assert archive["steps"].shape[0] == 1
        assert np.isfinite(archive["steps"]).all()
    scene = pv.read(log / "views/iteration_000002.vtm")
    net = scene["Part"]["actuator"]["BoundaryPart"]["net_0"]
    with np.load(log / "geometry/actuator/Surface-0_iter-1.npz") as archive:
        assert tuple(archive["basis_types"]) == ("BasisClamped", "BasisCircular")
        np.testing.assert_allclose(net.points, archive["control_points"], atol=1e-10)

    # Create a third step so a one-step replay of step 2 must remove stale results.
    resume = [binary, "resume", root, *args]
    subprocess.run(resume, check=True)
    history = log / "history_record.csv"
    original = history.read_bytes()
    third = [
        state / "surrogate_3.npz",
        log / "geometry/actuator/Surface-0_iter-3.npz",
        log / "geometryupdater/actuator/step_length_3.npz",
        log / "femodel&results/femodel_3.tfea",
        log / "femodel&results/design_gradient_3.npz",
        log / "femodel&results/result_load_case_1_iter_3.tres",
        log / "views/iteration_000003.vtm",
        log / "views/iteration_000003",
    ]
    for invalid in (
        ["--start-step", "5"],
        ["--start-step", "2", "--solver-devices", "invalid"],
    ):
        result = subprocess.run([*resume, *invalid], check=False)
        assert result.returncode != 0 and history.read_bytes() == original

    replay = [*resume, "--start-step", "2"]
    subprocess.run([*replay, "--keep-original"], check=True)
    (branch,) = set(folder.glob("*_T*")) - {root}
    assert history.read_bytes() == original and all(file.exists() for file in third)
    assert pv.read(branch / "log/views/iteration_000001.vtm").n_blocks
    assert not any((branch / file.relative_to(root)).exists() for file in third)

    subprocess.run(replay, check=True)
    assert not any(file.exists() for file in third)
    for run_dir in (root, branch):
        assert not (run_dir / "log/params").exists()
        lines = (run_dir / "log/history_record.csv").read_bytes().splitlines()
        assert lines[:2] == original.splitlines()[:2]
        assert len(lines) == 3 and lines[-1].startswith(b"2,")
        scene = pv.read(run_dir / "log/views/iteration_000002.vtm")
        np.testing.assert_allclose(
            scene["Part"]["actuator"]["BoundaryPart"]["net_0"].points, net.points
        )


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        run(sys.argv[1], Path(sys.argv[2]), Path(directory))
