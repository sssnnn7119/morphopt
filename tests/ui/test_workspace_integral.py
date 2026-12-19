"""Check the task editor's quadrature and bindings against the native parser."""

from collections.abc import Callable
from pathlib import Path
from textwrap import indent
from types import SimpleNamespace

import morphopt
import pytest
import torch
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.application.load_cases import WORKSPACE_AXES, synchronize_workspaces
from morphopt.ui.application.validation import DefinitionValidation
from morphopt.ui.codegen.workspace import workspace_integral_body
from morphopt.ui.model.problem import FEAComponentNode
from morphopt.utils.quadrature import actuation_boundary_gauss_points

EXAMPLE = Path(__file__).resolve().parents[2] / "example/03_bending_actuator.morph"


@pytest.mark.parametrize("kind", WORKSPACE_AXES)
@pytest.mark.parametrize("order", [1, 2, 3])
def test_workspace_quadrature_is_saved_in_kernel_order(kind, order, tmp_path):
    problem = ProblemLibrary.load(EXAMPLE)
    problem.add_component(
        FEAComponentNode.create("ConcentratedForce", name="force", rp_name="RP_1")
    )
    problem.solver.task_step_list = []
    n = len(WORKSPACE_AXES[kind])
    inputs = [{"parameters": [["force", i]], "upper": 0.1 * (i + 1)} for i in range(n)]
    inputs[0]["parameters"].append(["pressure_1", 0])
    term = {
        "type": "workspace",
        "kind": kind,
        "weight": 2.0,
        "normalization": 5.0,
        "reference_point_name": "RP_1",
        "gauss_order": order,
        "inputs": inputs,
    }
    problem.objective.objective_function = None
    problem.objective.objective_terms = [term]
    synchronize_workspaces(problem)
    points, *_ = actuation_boundary_gauss_points(
        [(0, entry["upper"]) for entry in inputs], order
    )
    assert len(term["case_names"]) == (4 * order if n == 2 else 6 * order**2)
    for name, point in zip(term["case_names"], points, strict=True):
        values = {key.name: row for key, row in problem.steps.step_values[name].items()}
        assert values["force"][:n] == pytest.approx(point)
        assert values["pressure_1"] == pytest.approx([point[0]])
    assert not DefinitionValidation(problem).collect()
    # Native tasks may specify all case names without editor-generated metadata.
    expected_names = list(term["case_names"])
    term.pop("case_signature")
    problem.steps.generated_by.clear()
    path = ProblemLibrary.save(problem, tmp_path / "task.morph")
    assert term["case_names"] == expected_names
    loaded = ProblemLibrary.load(path)
    assert loaded.objective.objective_terms[0]["case_names"] == term["case_names"]
    assert loaded.objective.objective_terms[0]["inputs"] == inputs
    if order == 2:
        morphopt.check(path)


def evaluate_workspace(
    axes: list[int],
    bounds: list[tuple[float, float]],
    motion_and_jacobian: Callable[[torch.Tensor], tuple[torch.Tensor, torch.Tensor]],
    order: int = 3,
) -> tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
    """Execute the generated body and capture its signed sum before abs()."""
    points, weights, tangents, orientations = actuation_boundary_gauss_points(
        bounds, order
    )
    names = [f"gauss_{index}" for index in range(len(points))]
    loads = [f"input_{index}" for index in range(len(axes))]
    results = {}
    for name, point in zip(names, points, strict=True):
        motion, jacobian = motion_and_jacobian(torch.tensor(point, dtype=torch.float64))
        state = torch.zeros(6, dtype=torch.float64)
        state[axes] = motion
        derivatives = {}
        for index, load in enumerate(loads):
            column = torch.zeros((6, 1), dtype=torch.float64)
            column[axes, 0] = jacobian[:, index]
            derivatives[load] = column
        assembly = SimpleNamespace(
            get_rgc_slice=lambda _reference: (0, 6),
            gc_to_rgc=lambda gc: gc,
            get_free_rgc_indices=lambda: torch.arange(6),
        )
        results[name] = SimpleNamespace(
            gc=state, jacobian=derivatives, apply=lambda bound=assembly: bound
        )
    body = workspace_integral_body(
        reference_point_name="RP",
        axes=axes,
        load_groups=[[(load, 0)] for load in loads],
        case_names=names,
        weights=weights.tolist(),
        tangents=tangents.tolist(),
        orientations=orientations.tolist(),
    )
    signed_sums = []

    def capture_abs(value: torch.Tensor) -> torch.Tensor:
        signed_sums.append(value)
        return value.abs()

    namespace = {"abs": capture_abs}
    exec("def evaluate(states):\n" + indent(body, "    "), namespace)  # noqa: S102 - exercise the generated callback
    measure = namespace["evaluate"](results)
    loss_body = workspace_integral_body(
        reference_point_name="RP",
        axes=axes,
        load_groups=[[(load, 0)] for load in loads],
        case_names=names,
        weights=weights.tolist(),
        tangents=tangents.tolist(),
        orientations=orientations.tolist(),
        factor=-2.0 / 5.0,
    )
    exec("def evaluate(states):\n" + indent(loss_body, "    "), namespace)  # noqa: S102 - exercise the generated callback
    loss = namespace["evaluate"](results)
    return measure, signed_sums[0], loss


@pytest.mark.parametrize("axes", [[0, 2], [0, 1, 2]])
def test_identity_map(axes: list[int]) -> None:
    dimensions = len(axes)

    def mapping(point: torch.Tensor) -> tuple[torch.Tensor, torch.Tensor]:
        return point, torch.eye(dimensions, dtype=torch.float64)

    measure, signed, loss = evaluate_workspace(axes, [(0.0, 1.0)] * dimensions, mapping)
    assert signed.item() == pytest.approx(float(dimensions))
    assert measure.item() == pytest.approx(1.0)
    assert loss.item() == pytest.approx(-0.4)


@pytest.mark.parametrize("order", [1, 2, 4])
@pytest.mark.parametrize("reflected", [False, True])
def test_planar_signed_area_and_maximization_gradient(
    order: int, reflected: bool
) -> None:
    scale = torch.tensor(1.3, dtype=torch.float64, requires_grad=True)
    matrix = torch.tensor([[1.0, 0.4], [0.2, 1.5]], dtype=torch.float64)
    if reflected:
        matrix[0] *= -1
    translation = torch.tensor([5.0, -7.0], dtype=torch.float64)

    def mapping(point: torch.Tensor) -> tuple[torch.Tensor, torch.Tensor]:
        return scale * (matrix @ point) + translation, scale * matrix

    measure, signed, loss = evaluate_workspace(
        [0, 2], [(0.0, 2.0), (0.0, 3.0)], mapping, order
    )
    signed_area = scale**2 * torch.linalg.det(matrix) * 6.0
    assert signed.item() == pytest.approx((2 * signed_area).item())
    assert measure.item() == pytest.approx(signed_area.abs().item())
    assert loss.item() == pytest.approx(-2.0 * measure.item() / 5.0)
    (gradient,) = torch.autograd.grad(loss, scale)
    expected = -2.0 / 5.0 * 2 * scale * torch.linalg.det(matrix).abs() * 6.0
    assert gradient.item() == pytest.approx(expected.item())
    assert gradient.item() < 0


def test_planar_nonlinear_map() -> None:
    def mapping(point: torch.Tensor) -> tuple[torch.Tensor, torch.Tensor]:
        x, y = point
        return torch.stack([x**2, y**3]), torch.diag(torch.stack([2 * x, 3 * y**2]))

    measure, signed, loss = evaluate_workspace(
        [0, 2], [(0.0, 2.0), (0.0, 3.0)], mapping
    )
    assert signed.item() == pytest.approx(216.0)
    assert measure.item() == pytest.approx(108.0)
    assert loss.item() == pytest.approx(-43.2)


@pytest.mark.parametrize("axes,divisor", [([0, 1, 2], 3.0), ([0, 2, 4], 3.0)])
@pytest.mark.parametrize("reflected", [False, True])
def test_spatial_signed_volume_and_maximization_gradient(
    axes: list[int], divisor: float, reflected: bool
) -> None:
    scale = torch.tensor(1.3, dtype=torch.float64, requires_grad=True)
    matrix = torch.tensor(
        [[1.0, 0.2, 0.1], [0.0, 2.0, 0.3], [0.0, 0.0, 3.0]], dtype=torch.float64
    )
    if reflected:
        matrix[0] *= -1
    translation = torch.tensor([5.0, -7.0, 9.0], dtype=torch.float64)

    def mapping(point: torch.Tensor) -> tuple[torch.Tensor, torch.Tensor]:
        return scale * (matrix @ point) + translation, scale * matrix

    measure, signed, loss = evaluate_workspace(
        axes, [(0.0, 2.0), (0.0, 3.0), (0.0, 4.0)], mapping
    )
    volume = scale**3 * torch.linalg.det(matrix) * 24.0
    assert signed.item() == pytest.approx((3 * volume).item())
    assert measure.item() == pytest.approx((3 * volume.abs() / divisor).item())
    assert loss.item() == pytest.approx(-2.0 * measure.item() / 5.0)
    (gradient,) = torch.autograd.grad(loss, scale)
    expected = (
        -2.0 / 5.0 * 9.0 / divisor * scale**2 * torch.linalg.det(matrix).abs() * 24.0
    )
    assert gradient.item() == pytest.approx(expected.item())
    assert gradient.item() < 0


@pytest.mark.parametrize("order", [2, 3, 4])
@pytest.mark.parametrize("reflected", [False, True])
def test_rotation_volume_correction_and_gradient(order: int, reflected: bool) -> None:
    scale = torch.tensor(1.3, dtype=torch.float64, requires_grad=True)
    matrix = torch.tensor(
        [[1.0, 0.2, 0.1], [0.0, 1.2, 0.3], [0.0, 0.0, 0.8]], dtype=torch.float64
    )
    if reflected:
        matrix[0] *= -1
    offset = torch.tensor([0.2, -0.15, 0.1], dtype=torch.float64)
    upper = torch.tensor([0.7, 0.8, 0.6], dtype=torch.float64)

    def mapping(point: torch.Tensor) -> tuple[torch.Tensor, torch.Tensor]:
        return scale * (matrix @ point) + offset, scale * matrix

    measure, signed, loss = evaluate_workspace(
        [3, 4, 5], [(0.0, value.item()) for value in upper], mapping, order
    )

    # Independently integrate div(rotation_flux)/24 = (1 - |r|²/12)/8
    # throughout the affine image, using the box's exact first two moments.
    mean_rotation = scale * (matrix @ (upper / 2)) + offset
    mean_squared_rotation = (
        mean_rotation.square().sum()
        + ((scale * matrix).square() * upper.square() / 12).sum()
    )
    signed_volume = scale**3 * torch.linalg.det(matrix) * upper.prod()
    expected = signed_volume * (1 - mean_squared_rotation / 12) / 8
    assert signed.item() == pytest.approx((24 * expected).item())
    assert measure.item() == pytest.approx(expected.abs().item())
    assert loss.item() == pytest.approx(-2.0 * expected.abs().item() / 5.0)
    (gradient,) = torch.autograd.grad(loss, scale)
    (expected_gradient,) = torch.autograd.grad(-2.0 * expected.abs() / 5.0, scale)
    assert gradient.item() == pytest.approx(expected_gradient.item())

    def value_at(value: float) -> torch.Tensor:
        return evaluate_workspace(
            [3, 4, 5],
            [(0.0, bound.item()) for bound in upper],
            lambda point: (value * (matrix @ point) + offset, value * matrix),
            order,
        )[2]

    delta = 1e-5
    finite_difference = (
        value_at(scale.item() + delta) - value_at(scale.item() - delta)
    ) / (2 * delta)
    assert gradient.item() == pytest.approx(finite_difference.item(), rel=1e-8)


def test_rotation_unit_box_matches_legacy_cubic_flux() -> None:
    measure, signed, _loss = evaluate_workspace(
        [3, 4, 5],
        [(0.0, 1.0)] * 3,
        lambda point: (point, torch.eye(3, dtype=torch.float64)),
        order=2,
    )
    assert measure.item() == pytest.approx(11 / 96)
    assert signed.item() == pytest.approx(11 / 4)


def test_position_volume_with_nonlinear_map_and_physical_pressure_bounds() -> None:
    scale = torch.tensor(1.3, dtype=torch.float64, requires_grad=True)
    offset = torch.tensor([1.0, 2.0, 3.0], dtype=torch.float64)
    bounds = [(0.0, 0.06), (0.0, 0.08), (0.0, 0.1)]

    def mapping(point: torch.Tensor) -> tuple[torch.Tensor, torch.Tensor]:
        x, y, z = point
        return (
            scale * torch.stack([x**2, y**3, z**2]) + offset,
            scale * torch.diag(torch.stack([2 * x, 3 * y**2, 2 * z])),
        )

    measure, signed, loss = evaluate_workspace([0, 1, 2], bounds, mapping)
    base_volume = 0.06**2 * 0.08**3 * 0.1**2
    expected = scale**3 * base_volume
    assert signed.item() == pytest.approx(3 * expected.item(), rel=1e-9, abs=1e-20)
    assert measure.item() == pytest.approx(expected.item(), rel=1e-9, abs=1e-20)
    (gradient,) = torch.autograd.grad(loss, scale)
    assert gradient.item() == pytest.approx(
        -2 / 5 * 3 * scale.item() ** 2 * base_volume, rel=1e-9, abs=1e-20
    )


def test_planar_edge_sign_order_with_nonlinear_shear() -> None:
    points, weights, tangents, orientations = actuation_boundary_gauss_points(
        [(0.0, 1.0)] * 2, 2
    )
    assert orientations.tolist() == [-1.0, -1.0, 1.0, 1.0, 1.0, 1.0, -1.0, -1.0]
    assert tangents[:, 0].tolist() == [1, 1, 1, 1, 0, 0, 0, 0]
    assert points[:2, 0].tolist() == [0.0, 0.0]
    assert points[2:4, 0].tolist() == [1.0, 1.0]
    assert points[4:6, 1].tolist() == [0.0, 0.0]
    assert points[6:8, 1].tolist() == [1.0, 1.0]

    # u = (p1 + 0.6*p2**2, p2) is injective, has det(J)=1 and unit area.
    contributions = []
    for (p1, p2), weight, (axis, _unused) in zip(
        points, weights, tangents, strict=True
    ):
        x, y = p1 + 0.6 * p2**2, p2
        dx, dy = (1.0, 0.0) if axis == 0 else (1.2 * p2, 1.0)
        contributions.append(weight * (x * dy - y * dx))
    signed_sum = sum(
        sign * value for sign, value in zip(orientations, contributions, strict=True)
    )
    proposed_signs = [-1.0] * 4 + [1.0] * 4
    proposed_sum = sum(
        sign * value for sign, value in zip(proposed_signs, contributions, strict=True)
    )
    assert signed_sum == pytest.approx(2.0)
    assert abs(signed_sum) / 2 == pytest.approx(1.0)
    assert abs(proposed_sum) / 2 == pytest.approx(0.8)
