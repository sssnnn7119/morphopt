"""Small CPU fixture for the bending objective, independent of the volume mesher."""

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import torchfea


def solve(height: float, loads: dict[str, float]) -> tuple:
    """Solve a tetrahedron with one free rotation under the task's pressure cases.

    Args:
        height (float): Reference height of the top node.
        loads (dict[str, float]): Independent pressure targets by case name.

    Returns:
        tuple: Controller and converged results in registration order.
    """
    controller = torchfea.FEAController(options=torchfea.StaticOptions(tolerance=1e-12))
    model = controller.definition
    nodes = torchfea.PartParameters([[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, height]])
    part = torchfea.PartDefinition(nodes, 1)
    material = torchfea.NeoHookeanLnJDefinition(
        torchfea.NeoHookeanLnJParameters(0.482, 4.8)
    )
    part.add_element(
        torchfea.elements.C3D4Definition([[0, 1, 2, 3]], material), "solid"
    )
    part.add_node_set([0, 1, 2], "base")
    part.add_node_set([3], "tip")
    part.add_surface(torchfea.SurfaceDefinition([("solid", [0], 2)]), "face")
    model.add_part(part, "actuator")
    model.add_instance(torchfea.InstanceDefinition("actuator"), "actuator-1")
    model.add_reference_point(
        torchfea.ReferencePointDefinition(torchfea.ReferencePointParameters([1, 0, 1])),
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


def verify(folder: Path) -> None:
    """Compare both MorphOpt adjoints with the same independent finite difference.

    Args:
        folder (Path): Temporary archive for the common equilibrium.

    Returns:
        None. Raises on any value or derivative mismatch.
    """
    task = json.loads(Path(sys.argv[2]).read_text())
    steps = next(node for node in task["root"]["children"] if node["kind"] == "steps")
    loads = {
        name: params["pressure_1"][0]
        for name, params in steps["params"]["step_values"].items()
    }
    model, results = solve(1.0, loads)
    model.save_model(folder / "femodel_1.tfea")
    for result in results:
        result.save(folder / f"result_{result.name}_iter_1.tres")
    target = results[1].gc[0] - results[0].gc[0]
    delta = 1e-5
    _, plus = solve(1 + delta, loads)
    _, minus = solve(1 - delta, loads)
    difference = (plus[1].gc[0] - plus[0].gc[0] - minus[1].gc[0] + minus[0].gc[0]) / (
        2 * delta
    )
    subprocess.run(
        [*sys.argv[1:4], str(folder), str(target.item()), str(difference.item())],
        check=True,
    )


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        verify(Path(directory))
