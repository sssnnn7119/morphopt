"""Small CPU fixture for the bending objective, independent of the volume mesher."""

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import torchfea


def solve(
    height: float, loads: dict[str, float], mu=0.482, kappa=4.8, rp_x=1.0
) -> tuple:
    """Solve a tetrahedron with one free rotation under the task's pressure cases.

    Args:
        height (float): Reference height of the top node.
        loads (dict[str, float]): Independent pressure targets by case name.
        mu (float): Base shear modulus before coupling to the design height.
        kappa (float): Bulk modulus.
        rp_x (float): X position of the constrained reference point.

    Returns:
        tuple: Controller and converged results in registration order.
    """
    controller = torchfea.FEAController(options=torchfea.StaticOptions(tolerance=1e-12))
    model = controller.definition
    nodes = torchfea.PartParameters([[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, height]])
    part = torchfea.PartDefinition(nodes, 1)
    material = torchfea.NeoHookeanLnJDefinition(
        torchfea.NeoHookeanLnJParameters(mu + 0.1 * (height**2 - 1), kappa)
    )
    part.add_element(torchfea.elements.C3D4Definition([[0, 1, 2, 3]], material), "C3D4")
    part.add_node_set([0, 1, 2], "base")
    part.add_node_set([3], "tip")
    part.add_surface(torchfea.SurfaceDefinition([("C3D4", [0], 2)]), "face")
    model.add_part(part, "actuator")
    model.add_instance(torchfea.InstanceDefinition("actuator"), "actuator-1")
    model.add_reference_point(
        torchfea.ReferencePointDefinition(
            torchfea.ReferencePointParameters([rp_x, 0, 1])
        ),
        "RP_1",
    )
    model.add_constraint(torchfea.CoupleDefinition("actuator-1", "tip", "RP_1"), "tie")
    model.add_boundary(
        torchfea.BoundaryConditionDefinition("actuator-1", "base"), "base"
    )
    model.add_boundary(
        torchfea.BoundaryConditionRpDefinition("RP_1", (0, 1, 2, 3, 5)), "hinge"
    )
    model.add_load(torchfea.PressureDefinition("actuator-1", "face"), "pressure_1")
    for step, pressure in loads.items():
        controller.solver.add_step(
            torchfea.WorkCondition(
                step, {"pressure_1": torchfea.PressureParameters(pressure)}
            )
        )
    return controller, controller.solve()


def pressure_jacobian(controller, results):
    """Extract the equilibrium rotation derivative with respect to pressure.

    Args:
        controller (torchfea.FEAController): Solved single-element model.
        results (list): Independent pressure equilibria.

    Returns:
        float: Rotation derivative for the positive pressure case.
    """
    analyzer = torchfea.StaticSensitivityAnalyzer(controller.definition, results)
    blocks = analyzer.get_jacobian(["load_case_1"], ["pressure_1"])
    return blocks["load_case_1"]["pressure_1"][0, 0].item()


def verify(folder: Path) -> None:
    """Compare parsed, compiled and mixed adjoints with independent finite differences.

    Args:
        folder (Path): Temporary archive for the common equilibrium.

    Returns:
        None. Raises on any value or derivative mismatch.
    """
    task = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))
    steps = next(node for node in task["root"]["children"] if node["kind"] == "steps")
    loads = {
        name: params["pressure_1"][0]
        for name, params in steps["params"]["step_values"].items()
    }
    objective = next(
        node for node in task["root"]["children"] if node["kind"] == "objective"
    )
    function = objective["params"]["objective_function"]
    linear = function["expression"]
    nonlinear = (
        "-(1 + positive_ry)^2^3 + sqrt(abs(negative_ry) + .25) * exp(sin(positive_ry)) "
        "/ (1 + 2.5e-1 * cos(negative_ry)) - log(1.5 + tan(negative_ry * positive_ry))"
    )
    function["expression"] = nonlinear
    (folder / "nonlinear.morph").write_text(json.dumps(task))
    # Combine a Python response with the built-in negative-pressure rotation.
    function["variables"]["positive_ry"] = {
        "type": "python",
        "function": "positive_ry",
        "steps": ["load_case_1"],
        "loads": [],
        "source": """import torchfea
from torchfea.sensitivity import StaticSensitivityState

def positive_ry(states):
    state = states["load_case_1"]
    assert StaticSensitivityState is torchfea.StaticSensitivityState
    assert isinstance(state, StaticSensitivityState)
    assembly = state.apply()
    begin, _ = assembly.get_rgc_slice("RP_1")
    return assembly.gc_to_rgc(state.gc)[begin + 4]
""",
    }
    (folder / "nonlinear_mixed.morph").write_text(json.dumps(task))
    function["expression"] = linear
    mixed = folder / "mixed.morph"
    mixed.write_text(json.dumps(task))
    function["expression"] = "negative_ry - positive_ry - positive_ry + negative_ry"
    (folder / "repeated.morph").write_text(json.dumps(task))
    function["expression"] = "(-positive_ry) + negative_ry"
    response = dict(type="displacement", step_name="load_case_2", reference_point_name="RP_1", component="ry")
    objective["params"]["metrics_terms"] = [dict(response, name="rotation"), dict(response, name="angle")]
    (folder / "observed.morph").write_text(json.dumps(task))
    del function["variables"]["negative_ry"]
    objective["params"]["objective_terms"] = [dict(response, direction="minimize", weight=1.0)]
    function["expression"] = "-positive_ry + term_0"
    (folder / "combined.morph").write_text(json.dumps(task))
    # Undo the built-in sign and weight in the expression, keeping the raw term in history.
    del objective["params"]["metrics_terms"]
    objective["params"]["objective_terms"][0].update(direction="maximize", weight=2.0)
    function["expression"] = nonlinear.replace("negative_ry", "(-term_0 / 2)")
    (folder / "nonlinear_combined.morph").write_text(json.dumps(task))
    model, results = solve(1.0, loads)
    model.save_model(folder / "femodel_1.tfea")
    for result in results:
        result.save(folder / f"result_{result.name}_iter_1.tres")
    target = results[1].gc[0] - results[0].gc[0]
    delta = 1e-5
    differences = []
    for index in range(4):
        point = [1.0, 0.482, 4.8, 1.0]
        point[index] += delta
        model_plus, plus = solve(point[0], loads, *point[1:])
        point[index] -= 2 * delta
        model_minus, minus = solve(point[0], loads, *point[1:])
        if index == 0:
            jacobian_difference = (
                pressure_jacobian(model_plus, plus)
                - pressure_jacobian(model_minus, minus)
            ) / (2 * delta)
        difference = (
            plus[1].gc[0] - plus[0].gc[0] - minus[1].gc[0] + minus[0].gc[0]
        ) / (2 * delta)
        differences.append(str(difference.item()))
    subprocess.run(
        [
            *sys.argv[1:3],
            str(mixed),
            str(folder),
            str(target.item()),
            *differences,
            str(jacobian_difference),
        ],
        check=True,
    )


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        verify(Path(directory))
