"""Run a full-resolution example on CPU and verify its saved solution independently."""

import csv
import json
import os
import subprocess
import sys
from pathlib import Path

import numpy as np
import pyvista as pv
from morphopt._bindings import torchfea


def check_objective(settings: dict, row: dict, motion: dict) -> None:
    """Compare recorded metrics and signed terms with the solved reference points.

    Args:
        settings (dict): Objective node parameters from the original task.
        row (dict): History entry for this iteration.
        motion (dict): Six motion components indexed by step and point name.

    Returns:
        None. Raises on missing metrics or inconsistent values.
    """
    metrics = json.loads(row["metrics"])
    if "objective_function" in settings:
        # The bundled bending example expresses the two signed rotations directly.
        assert (
            settings["objective_function"]["expression"] == "-positive_ry + negative_ry"
        )
        positive = motion["load_case_1", "RP_1"][4]
        negative = motion["load_case_2", "RP_1"][4]
        np.testing.assert_allclose(
            [metrics["objective_0"], metrics["objective_1"], float(row["objective"])],
            [-positive, negative, -positive + negative],
            rtol=1e-10,
            atol=1e-15,
        )
        return

    def displacement(term):
        axis = ("ux", "uy", "uz", "rx", "ry", "rz").index(term["component"])
        return motion[term["step_name"], term["reference_point_name"]][axis]

    expected = {}
    for term in settings["metrics_terms"]:
        expected[term.get("name") or str(len(expected))] = displacement(term)
    terms = []
    for i, term in enumerate(settings["objective_terms"]):
        name = f"objective_{i}"
        if term["type"] == "workspace":
            # The adjoint already solved the Jacobians. Check the sampled pose and
            # maximization sign here without an additional 24 tangent solves.
            assert term["kind"] == "workspace_pose"
            cases = term["case_names"]
            assert len(cases) == 6 * term["gauss_order"] ** 2
            pose = np.array(
                [motion[step, term["reference_point_name"]] for step in cases]
            )[:, [0, 2, 4]]
            assert np.linalg.matrix_rank(pose - pose[0]) == 3
            value = metrics[name]
            assert np.isfinite(value) and value < 0
        else:
            value = displacement(term)
            if term["direction"] == "maximize":
                value = -value
            elif term["direction"] == "target":
                value = (value - term["target"]) ** 2
            value *= term["weight"]
        expected[name] = value
        terms.append(value)
    assert metrics.keys() == expected.keys()
    for name, value in expected.items():
        np.testing.assert_allclose(metrics[name], value, rtol=1e-10, atol=1e-15)
    np.testing.assert_allclose(
        float(row["objective"]), sum(terms), rtol=1e-10, atol=1e-15
    )


def check_surfaces(
    log: Path, step: int, part: dict, scene, gradient: np.ndarray
) -> None:
    """Check transformed control points, fixed caps and the shape adjoint layout.

    Args:
        log (Path): Run log root.
        step (int): One-based outer iteration.
        part (dict): Boundary part node.
        scene: Reopened VTK multiblock for the solved state.
        gradient (np.ndarray): Archived gradients in control order.

    Returns:
        None. Raises if a symmetry, fixed point or mesh layout changed.
    """
    name = part["name"]
    geometry = log / "geometry" / name
    surfaces = scene["Part"][name]["BoundaryPart"]
    nodes = [node for node in part["children"] if node["kind"] == "surface"]
    count = 0
    for i, node in enumerate(nodes):
        net = surfaces[f"net_{i}"]
        assert net.n_points and surfaces[f"surface_{i}"].n_cells
        if node["params"]["is_updatable"]:
            count += net.n_points
        with np.load(geometry / f"Surface-{i}_iter-{step}.npz") as data:
            controls = data["control_points"]
            source, image, transform = data["correspondence"].T
            assert data["symmetry_generators"].shape[1:] == (3, 4)
            matrices = data["transforms"][transform]
            assert matrices.shape[1:] == (3, 4)
            mapped = (
                np.einsum("nij,nj->ni", matrices[:, :, :3], controls[source])
                + matrices[:, :, 3]
            )
            np.testing.assert_allclose(controls[image], mapped, atol=1e-10)
            if "fixed_control_indices" in data:
                fixed = data["fixed_control_indices"]
                with np.load(geometry / f"Surface-{i}_iter-{step - 1}.npz") as previous:
                    np.testing.assert_allclose(
                        controls[fixed], previous["control_points"][fixed], atol=1e-10
                    )
    assert gradient.shape == (count, 3)


def check_simp(
    log: Path, step: int, material: dict, scene, gradient: np.ndarray
) -> None:
    """Reconstruct the gripper density at the degree-one control grid nodes.

    Args:
        log (Path): Run log root.
        step (int): One-based outer iteration.
        material (dict): SIMP material node.
        scene: Reopened VTK multiblock for the solved state.
        gradient (np.ndarray): Sensitivity of all spline controls.

    Returns:
        None. Raises on a stale material checkpoint or inconsistent density field.
    """
    name = material["name"]
    settings = material["params"]
    folder = log / "materials" / name
    grid = scene["Material"][name]["SIMP_BSPFieldMaterials"]["mesh_0"]
    with np.load(folder / f"simp_material_iter_{step}.npz") as state:
        size = state["bsp_size"]
        assert state["degree"].item() == settings["degree"] == 1
        np.testing.assert_array_equal(state["bounding_box"], settings["bounding_box"])
        controls = state["cps"].ravel()
        assert controls.size == gradient.size == np.prod(size)
        assert np.isfinite(controls).all()
    if step == 1:
        previous = np.full(size, settings["initial_ratio"])
    else:
        with np.load(folder / f"simp_material_iter_{step - 1}.npz") as state:
            previous = state["cps"].astype(float).reshape(size)
    assert not np.allclose(controls, previous.ravel())
    np.testing.assert_array_equal(grid.dimensions, 2 * size - 1)
    mu = settings["mumax"]
    np.testing.assert_allclose(grid.field_data["density_max"], mu)
    density = grid.point_data["density"]
    assert np.isfinite(density).all() and density.min() > 0 and density.max() <= mu
    rho = 1 / (1 + np.exp(-previous))
    floor = settings["simp_ratio_min"]
    expected = mu * (
        floor + (1 - floor) * rho / (1 + settings["materialpenalty"] * (1 - rho))
    )
    np.testing.assert_allclose(
        density.reshape(grid.dimensions, order="F")[::2, ::2, ::2], expected
    )


def verify(task: dict, root: Path, count: int) -> None:
    """Read each checkpoint, including all solved load cases, without rerunning FEA.

    Args:
        task (dict): Original task definition.
        root (Path): Directory returned by the executable.
        count (int): Expected total number of accepted updates.

    Returns:
        None. Raises on inconsistent model, result, history, shape or material archives.
    """
    nodes = {node["kind"]: node for node in task["root"]["children"]}
    part = nodes["geometry"]["children"][0]
    material = nodes["materials"]["children"][0]
    step_values = nodes["steps"]["params"]["step_values"]
    cases = list(step_values)
    log = root / "log"
    folder = log / "femodel&results"
    assert not (log / "params").exists()
    assert not any(log.rglob("*.jpg"))
    assert json.loads((folder / "load_cases.json").read_text(encoding="utf-8")) == cases
    with (log / "history_record.csv").open(newline="", encoding="utf-8") as stream:
        rows = list(csv.DictReader(stream))
    assert len(rows) == count
    for i, row in enumerate(rows, 1):
        assert int(row["iteration"]) == i and int(row["num_elements"]) > 0
        assert all(t >= 0 for t in json.loads(row["time"]).values())
        for stats in json.loads(row["optimizers"]).values():
            assert stats["iterations"] > 0 and stats["solves"] > 0
        model = torchfea.FEAController.load_model(
            folder / f"femodel_{i}.tfea", devices=["cpu"]
        )
        assembly = model.initialize()
        instances = list(model.definition.instances)
        assert sum(len(assembly.get_instance(n).nodes) for n in instances) == int(
            row["num_nodes"]
        )
        path = log / "views" / f"iteration_{i:06d}.vtm"
        scene = pv.read(path)
        assert json.loads(
            (path.with_suffix("") / "load_cases.json").read_text(encoding="utf-8")
        ) == {s: instances for s in cases}
        motion = {}
        for step in cases:
            result = torchfea.StaticResult.load(folder / f"result_{step}_iter_{i}.tres")
            assert result.converged and result.name == step
            assembly.apply(None, result.work_condition)
            for load, expected in step_values[step].items():
                if expected:
                    actual = assembly.get_load(load).get_parameter_values()
                    np.testing.assert_allclose(actual.detach().cpu().numpy(), expected)
            full = assembly.gc_to_rgc(result.gc)
            for point in model.definition.reference_points:
                start, end = assembly.get_rgc_slice(point)
                motion[step, point] = full[start:end].cpu().numpy().copy()
            for instance in instances:
                mesh = scene["Displacement"][instance]
                field = mesh.point_data[f"U_{step}"]
                assert field.shape == (mesh.n_points, 3) and np.isfinite(field).all()
        check_objective(nodes["objective"]["params"], row, motion)
        with np.load(folder / f"design_gradient_{i}.npz") as gradients:
            for gradient in gradients.values():
                assert np.isfinite(gradient).all()
            if material["params"]["type"] == "SIMP_BSPFieldMaterials":
                gradient = gradients[f"materials/{material['name']}"]
                check_simp(log, i, material, scene, gradient)
            else:
                gradient = gradients[f"geometry/{part['name']}"]
                check_surfaces(log, i, part, scene, gradient)
            assert np.linalg.norm(gradient) > 0


def run(binary: Path, source: Path, parent: Path) -> None:
    """Run one original CPU update and resume the gripper from its saved field.

    Args:
        binary (Path): Compiled MorphOpt executable.
        source (Path): RAL task file.
        parent (Path): Parent for the timestamped run directories.

    Returns:
        None. Retains every generated result for inspection.
    """
    task = json.loads(source.read_text(encoding="utf-8"))
    destination = parent.resolve() / source.stem
    options = ["--device", "cpu", "--iterations", "1"]
    env = dict(os.environ, MORPHOPT_PYTHON="/missing/python")
    result = subprocess.run(
        [binary, "run", source, *options, "--output", destination],
        env=env,
        stdout=subprocess.PIPE,
        check=False,
        encoding="utf-8",
    )
    print(result.stdout)
    result.check_returncode()
    # Another test process can create a sibling run before this one finishes.
    (root,) = (
        Path(line.removeprefix("Result: "))
        for line in result.stdout.splitlines()
        if line.startswith("Result: ")
    )
    count = 1
    if source.stem == "05_gripper":
        saved = (root / "log/history_record.csv").read_bytes()
        executable = "morphopt.exe" if os.name == "nt" else "morphopt"
        subprocess.run(
            [root / "scripts/morphopt" / executable, "resume", root, *options],
            env=env,
            check=True,
        )
        assert (root / "log/history_record.csv").read_bytes().startswith(saved)
        count = 2
    verify(task, root, count)


if __name__ == "__main__":
    run(*map(Path, sys.argv[1:]))
