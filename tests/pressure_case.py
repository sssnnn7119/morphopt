"""Small CPU fixture for the bending objective, independent of the volume mesher."""

from collections.abc import Callable

import torch
import torchfea


def solve(height: float, loads: dict[str, float]) -> tuple:
    """Solve a tetrahedron with one free rotation under the task's pressure cases.

    Args:
        height (float): Reference height of the top node.
        loads (dict[str, float]): Independent pressure targets by case name.

    Returns:
        tuple: Model definition and converged results in registration order.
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
    return model, controller.solve()


def apply_design(definition: torchfea.AssemblyDefinition, nodes: torch.Tensor) -> None:
    """Bind live design coordinates to the sensitivity model.

    Args:
        definition (torchfea.AssemblyDefinition): Temporary model.
        nodes (torch.Tensor): Independent vertex coordinates.

    Returns:
        None. Updates the part in the supplied definition.
    """
    definition.get_part("actuator").parameters = torchfea.PartParameters(nodes)


def verify(objective: Callable, loads: dict[str, float]) -> None:
    """Compare the mixed objective derivative against independent equilibrium differences.

    Args:
        objective (Callable): C++ evaluator of the task's mixed objective.
        loads (dict[str, float]): Pressure values by step.

    Returns:
        None. Raises on a value or derivative mismatch.
    """
    model, results = solve(1.0, loads)
    analyzer = torchfea.StaticSensitivityAnalyzer(model, results)
    design = model.get_part("actuator").parameters.nodes

    def checked(states: dict) -> torch.Tensor:
        """Check the mixed expression against the single free Ry coordinate.

        Args:
            states (dict): Borrowed sensitivity states.

        Returns:
            torch.Tensor: Mixed scalar with both gradient paths.
        """
        loss = objective(states)
        torch.testing.assert_close(loss, results[1].gc[0] - results[0].gc[0])
        return loss

    derivative = analyzer.get_sensitivity(list(loads), design, apply_design, checked)[
        3, 2
    ]
    delta = 1e-5
    _, plus = solve(1 + delta, loads)
    _, minus = solve(1 - delta, loads)
    difference = (plus[1].gc[0] - plus[0].gc[0] - minus[1].gc[0] + minus[0].gc[0]) / (
        2 * delta
    )
    torch.testing.assert_close(derivative, difference, rtol=1e-5, atol=1e-8)
    print(
        f"Adjoint = {derivative.item():.10g}, finite difference = {difference.item():.10g}"
    )
