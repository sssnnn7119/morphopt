"""Verify native fields and exports against a single pressure-loaded tetrahedron."""

import csv
import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np
import pyvista as pv
import torchfea
from pressure_case import solve

MU, KAPPA = 0.482, 4.8


def compare(prefix: Path, controller, result) -> None:
    """Compare archived nodal fields, tensor components, Gauss data and RP rotations."""
    assembly = controller.assembly
    assembly.prepare()
    assembly.apply(None, result.work_condition)
    rgc = assembly.gc_to_rgc(result.gc).detach().cpu().numpy()
    u = rgc[slice(*assembly.get_rgc_slice("actuator-1"))].reshape(4, 3)
    rp = rgc[slice(*assembly.get_rgc_slice("RP_1"))]
    magnitude = np.linalg.norm(u, axis=1)

    # The unit C3D4 has constant deformation, and its single Gauss point is the centroid.
    identity = np.eye(3)
    nodes = np.vstack((np.zeros(3), identity))
    gradient = identity + (u[1:] - u[0]).T
    jacobian = np.linalg.det(gradient)
    strain = (gradient.T @ gradient - identity) / 2
    # Closed-form NeoHookeanLnJ response for pressure_case.solve's default material.
    b = gradient @ gradient.T * jacobian ** (-2 / 3)
    deviator = MU * (b - np.trace(b) * identity / 3) / jacobian
    stress = deviator + KAPPA * np.log(jacobian) / jacobian * identity
    energy = (MU * (np.trace(b) - 3) + KAPPA * np.log(jacobian) ** 2) / 2
    mises = np.sqrt(1.5) * np.linalg.norm(deviator)
    components = ([0, 1, 2, 0, 0, 1], [0, 1, 2, 1, 2, 2])
    s, e = stress[components], strain[components]
    tensors = (
        "S_Mises S11 S22 S33 S12 S13 S23 E11 E22 E33 E12 E13 E23 strain_energy_density"
    )
    values = [mises, *s, *e, energy]

    info = json.loads(prefix.with_suffix(".json").read_text(encoding="utf-8"))
    mesh = pv.read(prefix.with_suffix(".vtp"))
    assert mesh.n_points == 4 and mesh.n_cells == 4
    np.testing.assert_allclose(mesh.points, nodes)
    np.testing.assert_allclose(mesh["U"], u, atol=1e-11)
    assert info["fields"] == ("U_mag U1 U2 U3 " + tensors).split()
    for key, expected in zip(info["fields"], [magnitude, *u.T, *values], strict=True):
        np.testing.assert_allclose(mesh[key], expected, atol=1e-11)

    def table(suffix, columns, expected):
        with prefix.with_suffix(suffix).open(encoding="utf-8", newline="") as file:
            reader = csv.reader(file)
            assert next(reader) == columns.split()
            for row, reference in zip(reader, expected, strict=True):
                for actual, value in zip(row, reference, strict=True):
                    if isinstance(value, str):
                        assert actual == value
                    else:
                        np.testing.assert_allclose(float(actual), value, atol=1e-11)

    table(
        ".csv",
        "instance node_id X Y Z U1 U2 U3 U x y z " + tensors,
        [
            ["actuator-1", i + 1, *x, *u[i], magnitude[i], *(x + u[i]), *values]
            for i, x in enumerate(nodes)
        ],
    )
    centroid = nodes.mean(axis=0)
    energies = [energy, 1 / 6, energy / 6]
    table(
        ".elements.csv",
        "instance element_block element_id integration_point CX CY CZ X Y Z "
        "strain_energy_density reference_volume strain_energy "
        "S11 S22 S33 S12 S13 S23 S_Mises E11 E22 E33 E12 E13 E23",
        [["actuator-1", "C3D4", 1, 1, *centroid, *centroid, *energies, *s, mises, *e]],
    )
    position = np.array([1, 0, 1])
    translation = [*rp[:3], np.linalg.norm(rp[:3])]
    rotation = [*rp[3:], np.linalg.norm(rp[3:])]
    table(
        ".reference_points.csv",
        "reference_point_id reference_point X Y Z U1 U2 U3 U UR1 UR2 UR3 UR x y z",
        [[1, "RP_1", *position, *translation, *rotation, *(position + rp[:3])]],
    )


def verify_inp(root: Path, model: Path, solution) -> None:
    """Exercise the saved solver, parts-only deck and one archived pressure case."""
    output = root / "analysis deck.inp"
    result = root / "result_bend_iter_17.tres"
    solution.save(result)
    saved = result.read_bytes()

    def export(*options: str) -> str:
        subprocess.run([sys.argv[1], "inp", model, output, *options], check=True)
        return output.read_text(encoding="utf-8").lower()

    original = export()
    assert "*step, name=bend, nlgeom=yes" in original
    assert "actuator-1.face, p, 0.04" in original
    assert "*step, name=bend, nlgeom=no" in export("--linear")

    parts = export("--parts")
    assert parts.startswith("*heading\nmorphopt part meshes\n*part, name=actuator")
    assert "*element, type=c3d4" in parts and parts.rstrip().endswith("*end part")
    assert all(tag not in parts for tag in ("*assembly", "*step", "*material"))

    deck = export("bend")
    assert deck.count("*step,") == 1 and "nlgeom=yes" in deck
    assert "actuator-1.face, p, 0.02" in deck and "*boundary" in deck
    assert "*hyperelastic, neo hooke" in deck and "uhyper" not in deck
    constants = deck.split("*hyperelastic, neo hooke\n")[1].splitlines()[0]
    np.testing.assert_allclose(np.fromstring(constants, sep=","), [MU / 2, 2 / KAPPA])
    assert deck.replace("nlgeom=yes", "nlgeom=no") == export("bend", "--linear")
    backup = output.read_bytes()
    for invalid in (["missing"], ["--invalid"], ["--parts", "bend"]):
        failed = subprocess.run(
            [sys.argv[1], "inp", model, output, *invalid],
            check=False,
            capture_output=True,
        )
        assert failed.returncode and output.read_bytes() == backup
    assert result.read_bytes() == saved


def verify(root: Path) -> None:
    """Load an equilibrium, change pressure, disable it and reject invalid edits."""
    controller, (result,) = solve(1.0, {"bend": 0.04}, mu=MU, kappa=KAPPA)
    model = root / "femodel_17.tfea"
    source = root / "solution.tres"
    controller.save_model(model)
    result.save(source)
    original = (model.read_bytes(), source.read_bytes())
    request = root / "input.json"
    data = {"model": str(model), "result": str(source), "case": "bend"}

    def run(name: str, *, valid=True) -> Path:
        prefix = root / name
        request.write_text(json.dumps(data), encoding="utf-8")
        process = subprocess.run(
            [sys.argv[1], "analyze", request, prefix], check=valid, capture_output=True
        )
        if not valid:
            assert process.returncode and not prefix.with_suffix(".json").exists()
        return prefix

    loaded = run("loaded")
    compare(loaded, controller, result)
    assert not loaded.with_suffix(".tfea").exists()
    data["loads"] = {"pressure_1": [0.02]}
    edited = run("edited")
    private = torchfea.FEAController.load_model(
        edited.with_suffix(".tfea"), devices=["cpu"]
    )
    private.initialize()
    solution = torchfea.StaticResult.load(edited.with_suffix(".tres"))
    assert solution.model_hash == private.definition.get_model_hash()
    assert not np.allclose(result.gc, solution.gc)
    compare(edited, private, solution)
    verify_inp(root, model, solution)

    data["loads"] = {}
    unloaded = run("unloaded")
    info = json.loads(unloaded.with_suffix(".json").read_text(encoding="utf-8"))
    assert not info["loads"][0]["enabled"]
    np.testing.assert_allclose(
        pv.read(unloaded.with_suffix(".vtp"))["U"], 0, atol=1e-10
    )
    data["loads"] = {"pressure_1": [0, 1]}
    run("bad_length", valid=False)
    data["loads"] = {"pressure_2": [0.02]}
    run("bad_load", valid=False)
    data["case"] = "other"
    run("bad_case", valid=False)
    assert original == (model.read_bytes(), source.read_bytes())


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        verify(Path(directory))
