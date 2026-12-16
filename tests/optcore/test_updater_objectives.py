"""Physical curvature models, objective adapters and outer restart persistence."""

from pathlib import Path
from types import SimpleNamespace

import morphopt
import pytest
import torch
from scipy.optimize import BFGS, SR1

from morphopt.optcore.controller import Controller
from morphopt.optcore.modelparams import FEAParams, GeometryParams, MaterialsParams, Params
from morphopt.optcore.modelparams.materials import MaterialModels
from morphopt.optcore.objfunc import ObjectiveFunction
from morphopt.optcore.protocal import ProtocalSavable
from morphopt.optcore.updaters import BaseUpdater, QuadraticHistory, Updaters
from morphopt.optcore.strategies import (
    FixedUpdate, UpdateStrategy,
)
from morphopt.shapeopt.boundary_part import BoundaryPart
from morphopt.shapeopt.strategies import AdaptiveShapeUpdate, SensitivityShapeUpdate
from morphopt.shapeopt.objectivefuncs import ShapeDerivative, QuadraticShapeDerivative
from morphopt.shapeopt.objectivefuncs.boundarys import MinRadius
from morphopt.shapeopt.surfaces.base_surface import BaseSurface
from morphopt.shapeopt.update_boundary_part import UpdaterBoundaryPart
from morphopt.simp.objectivefuncs import Sensitivity, QuadraticSensitivity
from morphopt.simp.simpmaterial import SIMP_BSPFieldMaterials
from morphopt.simp.update_simpmaterial import UpdaterSIMPMaterial


@pytest.fixture(autouse=True)
def double_precision():
    previous = torch.get_default_dtype()
    torch.set_default_dtype(torch.float64)
    yield
    torch.set_default_dtype(previous)


@pytest.mark.parametrize("bound", ["MinValue", "MaxValue"])
@pytest.mark.parametrize("sensitivity_scale", [0.0, 1e-12, 1e12])
def test_material_bound_penalties_preserve_values_and_native_derivatives(
    bound, sensitivity_scale,
):
    from morphopt.simp.objectivefuncs import boundarys

    points = torch.tensor([[-1.0], [-0.3], [0.6], [1.5]])
    factory = getattr(boundarys, bound)
    kwargs = {"xmin": 0.0} if bound == "MinValue" else {"xmax": 0.5}
    penalty = factory(**kwargs, threshold=0.2, barrier_thre=1.0, barrier_ratio=0.5, p=3)
    penalty.initialize(cps0=points, sensitivity=torch.full_like(points, sensitivity_scale))

    def reference(values):
        violation = 0.2 - values if bound == "MinValue" else values - 0.3
        return torch.clamp((violation - 0.5) / 0.5, min=0).pow(3).sum().reshape(1)

    torch.testing.assert_close(penalty(points), reference(points))
    torch.testing.assert_close(torch.func.jacrev(penalty)(points), torch.func.jacrev(reference)(points))
    feasible = torch.ones_like(points) if bound == "MinValue" else torch.zeros_like(points)
    torch.testing.assert_close(penalty(feasible), torch.zeros(1))
    torch.testing.assert_close(torch.func.jacrev(penalty)(feasible), torch.zeros((1, 4, 1)))


def test_direct_hessian_matches_independent_dense_bfgs():
    model = QuadraticHistory(memory_size=3)
    hessian = torch.tensor([[4.0, 0.4, 0.0], [0.4, 2.0, 0.2], [0.0, 0.2, 3.0]])
    points = [torch.tensor(value) for value in (
        [0.0, 0.0, 0.0], [0.2, 0.1, -0.1], [0.1, -0.2, 0.1],
        [-0.3, 0.1, 0.2], [0.0, 0.2, -0.2], [0.1, 0.3, -0.1],
    )]
    for point in points:
        model.observe(point, hessian @ point)
    assert model.history_size == 3
    retained_steps = [new - old for old, new in zip(points[-4:-1], points[-3:])]
    last = retained_steps[-1]
    change = hessian @ last
    scale = float((change @ change) / (last @ change))
    reference = BFGS(init_scale=scale)
    reference.initialize(3, "hess")
    for step in retained_steps:
        reference.update(step.numpy(), (hessian @ step).numpy())
    actual = torch.stack([model.hessian_product(axis) for axis in torch.eye(3)], dim=1)
    torch.testing.assert_close(actual, torch.tensor(reference.get_matrix()))
    torch.testing.assert_close(actual @ last, hessian @ last)
    assert torch.linalg.eigvalsh(actual).min() > 0
    inverse = torch.stack([
        model.inverse_hessian_product(axis) for axis in torch.eye(3)
    ], dim=1)
    torch.testing.assert_close(inverse, torch.linalg.inv(actual))
    torch.testing.assert_close(inverse @ change, last)
    # Both the automatic gradient and Hessian use B, not B^{-1}.
    trial = points[-1] + torch.tensor([0.02, -0.01, 0.03])
    torch.testing.assert_close(torch.func.jacrev(model)(trial), hessian @ points[-1] + actual @ (trial - points[-1]))
    torch.testing.assert_close(torch.func.hessian(model)(trial), actual)
    assert float(model(points[-1])) == 0.0


def test_first_observation_and_invalid_curvature_stay_linear():
    model = QuadraticHistory()
    model.observe(torch.zeros(2), torch.tensor([1.0, 2.0]))
    trial = torch.tensor([0.1, 0.2])
    torch.testing.assert_close(model.inverse_hessian_product(trial), trial)
    assert model(trial) == pytest.approx(0.5)
    model.observe(torch.zeros(2), torch.tensor([2.0, 3.0]))  # zero step
    model.observe(torch.ones(2), torch.tensor([1.0, 2.0]))  # negative curvature
    model.observe(torch.tensor([2.0, 1.0]), torch.tensor([1.0, 3.0]))  # orthogonal
    assert model.history_size == 0
    torch.testing.assert_close(torch.func.jacrev(model)(trial), torch.tensor([1.0, 3.0]))


@pytest.mark.parametrize("memory_size", [1, 2, 4])
def test_sr1_matches_dense_reference_after_history_eviction(memory_size):
    model = QuadraticHistory(memory_size, update_method="sr1")
    hessian = torch.tensor([[-4.0, 0.4, 0.0], [0.4, 2.0, 0.2], [0.0, 0.2, 3.0]])
    points = [torch.tensor(value) for value in (
        [0.0, 0.0, 0.0], [0.2, 0.1, -0.1], [0.1, -0.2, 0.1],
        [-0.3, 0.1, 0.2], [0.0, 0.2, -0.2], [0.1, 0.3, -0.1],
    )]
    for point in points:
        model.observe(point, hessian @ point)
    assert model.history_size == memory_size
    reference = SR1(init_scale=0.0)
    reference.initialize(3, "hess")
    for step, change in zip(model._steps, model._changes):
        reference.update(step.numpy(), change.numpy())
    actual = torch.stack([model.hessian_product(axis) for axis in torch.eye(3)], dim=1)
    torch.testing.assert_close(actual, torch.tensor(reference.get_matrix()))
    torch.testing.assert_close(actual, actual.T)
    torch.testing.assert_close(actual @ model._steps[-1], model._changes[-1])


@pytest.mark.parametrize("scale", [1e-14, 1.0, 1e14])
def test_sr1_recovers_indefinite_curvature_and_preserves_native_gradient(scale):
    model = QuadraticHistory(update_method="sr1")
    hessian = scale * torch.tensor([[-2.0, 0.5], [0.5, 3.0]])
    linear = scale * torch.tensor([2.0, -1.0])
    for point in (torch.zeros(2), torch.tensor([1.0, 0.0]), torch.ones(2)):
        model.observe(point, hessian @ point + linear)
    assert model.history_size == 2
    assert model._steps[0] @ model._changes[0] < 0
    torch.testing.assert_close(torch.func.hessian(model)(point), hessian, rtol=1e-10, atol=0)
    assert torch.linalg.eigvalsh(torch.func.hessian(model)(point)).min() < 0
    torch.testing.assert_close(torch.func.grad(model)(point), hessian @ point + linear, rtol=1e-10, atol=0)
    trial = point + torch.tensor([0.01, -0.02])
    torch.testing.assert_close(torch.func.grad(model)(trial), hessian @ trial + linear, rtol=1e-10, atol=0)
    assert float(model(point)) == 0.0
    with pytest.raises(ValueError, match="only used with BFGS"):
        model.inverse_hessian_product(point)


def test_sr1_skips_zero_steps_and_small_denominators_but_updates_anchor():
    model = QuadraticHistory(update_method="sr1")
    model.observe(torch.zeros(2), torch.zeros(2))
    model.observe(torch.zeros(2), torch.ones(2))
    point = torch.tensor([1.0, 0.0])
    gradient = torch.tensor([1.0 + 1e-10, 2.0])
    model.observe(point, gradient)
    assert model.history_size == 0
    torch.testing.assert_close(model.point, point)
    torch.testing.assert_close(model.gradient, gradient)
    torch.testing.assert_close(model.hessian_product(point), torch.zeros(2))
    # The next pair starts at the skipped observation and has negative curvature.
    model.observe(torch.ones(2), gradient + torch.tensor([0.0, -2.0]))
    assert model.history_size == 1
    torch.testing.assert_close(model.hessian_product(torch.tensor([0.0, 1.0])), torch.tensor([0.0, -2.0]))
    # An exactly represented secant needs no additional rank-one update.
    model.observe(torch.tensor([1.0, 2.0]), gradient + torch.tensor([0.0, -4.0]))
    assert model.history_size == 1


def test_sr1_checkpoint_and_layout_reset_preserve_signed_history(tmp_path):
    model = QuadraticHistory(2, update_method="sr1")
    hessian = torch.diag(torch.tensor([-2.0, 3.0]))
    layout = (2, 1)
    for point in (torch.zeros(2), torch.tensor([1.0, 0.0]), torch.ones(2)):
        model.observe(point, hessian @ point, layout)
    model.save(str(tmp_path), 2)
    resumed = QuadraticHistory(2, update_method="sr1")
    resumed.load(str(tmp_path), 2)
    trial = torch.tensor([0.8, 1.2])
    torch.testing.assert_close(resumed(trial), model(trial))
    torch.testing.assert_close(torch.func.hessian(resumed)(trial), hessian)
    for history in (model, resumed):
        history.observe(trial, hessian @ trial, layout)
    torch.testing.assert_close(torch.func.hessian(resumed)(trial), torch.func.hessian(model)(trial))
    resumed.observe(trial, hessian @ trial, (1, 2))
    assert resumed.history_size == 0
    torch.testing.assert_close(resumed.hessian_product(trial), torch.zeros(2))


def test_layout_change_discards_history_and_bad_observations_fail():
    model = QuadraticHistory()
    model.observe(torch.zeros(2), torch.zeros(2), (2, 1))
    model.observe(torch.ones(2), torch.ones(2), (2, 1))
    assert model.history_size == 1
    model.observe(torch.ones(2), torch.ones(2), (1, 2))
    assert model.history_size == 0
    model.observe(torch.zeros(3), torch.ones(3))
    assert model.point.numel() == 3
    with pytest.raises(ValueError, match="same size"):
        model.observe(torch.zeros(2), torch.zeros(3))
    with pytest.raises(ValueError, match="finite"):
        model.observe(torch.tensor([float("nan")]), torch.ones(1))


@pytest.mark.parametrize("memory_size", [0, -1, 1.5, True])
def test_invalid_memory_size(memory_size):
    with pytest.raises(ValueError, match="positive integer"):
        QuadraticHistory(memory_size)


def test_snapshot_restores_anchor_and_next_secant(tmp_path: Path):
    uninterrupted = QuadraticHistory(2)
    for value in (0.0, 0.2, 0.5):
        point = torch.tensor([value, 2 * value])
        uninterrupted.observe(point, 3 * point)
    assert isinstance(uninterrupted, ProtocalSavable)
    saved: ProtocalSavable = uninterrupted
    saved.save(foldpath=str(tmp_path), iteration=3)
    assert (tmp_path / "surrogate_3.npz").is_file()
    resumed = QuadraticHistory(2)
    resumed.load(foldpath=str(tmp_path), iteration=3)
    for model in (uninterrupted, resumed):
        model.observe(torch.tensor([0.7, 1.4]), torch.tensor([2.1, 4.2]))
    assert resumed.history_size == 2
    trial = torch.tensor([0.8, 1.5])
    torch.testing.assert_close(resumed(trial), uninterrupted(trial))
    torch.testing.assert_close(torch.func.jacrev(resumed)(trial), torch.func.jacrev(uninterrupted)(trial))


def test_unobserved_model_checkpoint(tmp_path: Path):
    model = QuadraticHistory()
    model.save(foldpath=str(tmp_path), iteration=0)
    model.observe(torch.ones(2), torch.ones(2))
    model.load(foldpath=str(tmp_path), iteration=0)
    assert model.point is None
    assert model.history_size == 0
    model.observe(torch.ones(2), torch.ones(2))
    assert model.history_size == 0


@pytest.mark.parametrize("curvature", [-3.0, 3.0])
def test_material_quadratic_model_preserves_native_gradient_and_curvature(curvature):
    objective = QuadraticSensitivity()
    first = torch.tensor([0.2, 0.1])
    second = torch.tensor([0.5, 0.2])
    for point in (first, second):
        objective.initialize(gradient=curvature * point, cps0=point, step_length=torch.ones(2))
    step = second - first
    # With a zero SR1 base, one observation pair identifies the observed
    # direction; the orthogonal direction has no invented curvature.
    hessian = curvature * torch.outer(step, step) / (step @ step)
    trial = second + 0.1 * step
    torch.testing.assert_close(
        torch.func.jacrev(objective)(trial), curvature * trial
    )
    assert objective.history.history_size == 1
    torch.testing.assert_close(objective.history.gradient, curvature * second)
    torch.testing.assert_close(torch.func.hessian(objective)(trial), hessian)
    assert objective.history.update_method == "sr1"


class ControlSurface(BaseSurface):
    """Small physical control-coordinate interface for updater integration."""

    def __init__(self, points: torch.Tensor, active: bool = True):
        super().__init__()
        self.points = points.clone()
        self.is_updatable = active

    @property
    def num_variables(self) -> int:
        return self.points.numel()

    def get_surface_parameters(self) -> torch.Tensor:
        return self.points

    @property
    def control_points(self) -> torch.Tensor:
        return self.points

    def get_points_weight(self) -> torch.Tensor:
        return torch.ones(len(self.points))

    def set_surface_parameters(self, values: torch.Tensor) -> None:
        self.points = values.reshape_as(self.points)

    def update_variables(self, x_change: torch.Tensor) -> None:
        self.points = self.points + x_change.reshape_as(self.points)

    def get_geometry_values(self) -> tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        return self.points, torch.zeros(len(self.points), 3, 2), torch.zeros(len(self.points), 3, 3)


def make_shape_updater(
    *,
    update_strategy: UpdateStrategy | None = None,
) -> UpdaterBoundaryPart:
    part = BoundaryPart()
    part._name = "body"
    part.add_surface_interface(ControlSurface(torch.tensor([[0.2, 0.3, 0.4]])))
    part.add_surface_interface(ControlSurface(torch.tensor([[0.0, 0.0, 1.0]]), active=False))
    updater = UpdaterBoundaryPart(
        max_step_iter=5, max_step_length=0.05,
        update_strategy=update_strategy,
    )
    updater.bind_target(part)
    updater.add_objective_function(QuadraticShapeDerivative(memory_size=2))
    updater.initialize()
    return updater


@pytest.mark.parametrize("base", [UpdaterBoundaryPart, morphopt.UpdaterOffsetBoundaryPart])
def test_shape_strategies_are_available_through_self_before_initialization(base):
    class Shape(base):
        def __init__(self):
            super().__init__(
                update_strategy=self.strategies.AdaptiveShapeUpdate(),
            )

    first, second = Shape(), Shape()
    assert first.strategies.FixedUpdate is FixedUpdate
    assert isinstance(first.update_strategy, AdaptiveShapeUpdate)
    assert first.update_strategy is not second.update_strategy
    first.update_strategy.state["limit"] = {"weight": 2.0}
    assert second.update_strategy.state == {}


def test_shape_step_lengths_follow_each_surface_and_control_point():
    part = BoundaryPart()
    first = ControlSurface(torch.tensor([[1.0, 2.0, 3.0], [4.0, 5.0, 6.0]]))
    fixed = ControlSurface(torch.tensor([[7.0, 8.0, 9.0]]), active=False)
    last = ControlSurface(torch.tensor([[10.0, 11.0, 12.0]]))
    for surface in (first, BaseSurface(), fixed, last):
        part.add_surface_interface(surface)
    before = part.get_parameters()
    delta = torch.tensor([
        [3.0, 0.0, 0.0], [0.0, 4.0, 0.0],
        [1.0, 1.0, 1.0], [0.0, 0.0, 5.0],
    ])
    steps = [torch.tensor([0.2, 0.6]), torch.empty(0), torch.tensor([0.8]), torch.tensor([0.4])]
    part.update_variables(delta.flatten(), max_step_length=steps)
    expected_first = torch.tensor([
        [0.2 * 2 / torch.pi * torch.atan(torch.tensor(3.0)), 0.0, 0.0],
        [0.0, 0.6 * 2 / torch.pi * torch.atan(torch.tensor(4.0)), 0.0],
    ])
    expected_last = torch.tensor([[0.0, 0.0, 0.4 * 2 / torch.pi * torch.atan(torch.tensor(5.0))]])
    torch.testing.assert_close(first.points, before[0].reshape(-1, 3) + expected_first)
    torch.testing.assert_close(fixed.points.flatten(), before[2])
    torch.testing.assert_close(last.points, before[3].reshape(-1, 3) + expected_last)


@pytest.mark.parametrize("objective_type", [ShapeDerivative, QuadraticShapeDerivative])
@pytest.mark.parametrize("scale", [0.0, 1e-8, 1.0, 1e8])
def test_shape_proxy_preserves_native_sensitivity(objective_type, scale):
    updater = make_shape_updater()
    active = updater.surface_interfaces[0]
    anchor = active.points.clone()
    r, _, _ = updater.part.get_geometry_values()
    gradient = scale * torch.tensor([2.0, -3.0, 0.0, 10.0, -20.0, 5.0])
    original_gradient = gradient.clone()
    objective = objective_type()
    objective.initialize(gradient=gradient, r0=r, surfaces=updater.surface_interfaces)

    def evaluate(points: torch.Tensor) -> torch.Tensor:
        active.points = points
        return objective(r)

    actual = torch.func.grad(evaluate)(anchor)
    active.points = anchor
    torch.testing.assert_close(actual.flatten(), original_gradient[:3])
    delta = torch.tensor([[0.03, -0.02, 0.01]])
    torch.testing.assert_close(evaluate(anchor + delta), original_gradient[:3] @ delta.flatten())
    torch.testing.assert_close(gradient, original_gradient)
    if isinstance(objective, QuadraticShapeDerivative):
        torch.testing.assert_close(objective.history.gradient, original_gradient[:3])


@pytest.mark.parametrize("objective_type", [Sensitivity, QuadraticSensitivity])
@pytest.mark.parametrize("scale", [0.0, 1e-8, 1.0, 1e8])
def test_material_proxy_preserves_native_sensitivity(objective_type, scale):
    objective = objective_type()
    anchor = torch.tensor([0.2, 0.4, 0.6])
    gradient = scale * torch.tensor([2.0, -3.0, 0.0])
    original_gradient = gradient.clone()
    objective.initialize(gradient=gradient, cps0=anchor, step_length=torch.ones(3))
    torch.testing.assert_close(objective.sensitivity, original_gradient)
    torch.testing.assert_close(torch.func.grad(objective)(anchor), original_gradient)
    torch.testing.assert_close(gradient, original_gradient)
    if isinstance(objective, QuadraticSensitivity):
        torch.testing.assert_close(objective.history.gradient, original_gradient)


def test_geometric_integral_is_independent_of_physical_gradient():
    updater = make_shape_updater(update_strategy=FixedUpdate())
    updater.add_constraints(MinRadius(radius=0.5))
    values = []
    for scale in (1.0, 100.0, 0.0):
        updater.reinitialize(gradient=scale * torch.cat(updater.part.get_parameters()))
        trial = torch.zeros(updater.part.num_variables)
        values.append(updater.closure(trial, return_list=True)[1][0])
        assert updater.constraint_weights == {"MinRadius_0": 1.0}
    assert values[0] > 0
    for value in values[1:]:
        torch.testing.assert_close(value, values[0])


def test_geometric_integral_preserves_area_under_quadrature_refinement():
    def evaluate(count: int) -> tuple[torch.Tensor, torch.Tensor]:
        points = torch.tensor([[0.4, 0.0, 0.0]]).repeat(count, 1)
        surface = ControlSurface(points)
        r, rdu, rdu2 = surface.get_geometry_values()
        weights = torch.full((count,), 2.0 / count)
        penalty = MinRadius(radius=0.5)
        penalty.initialize(
            r0=[r], rdu0=[rdu], rdu20=[rdu2],
            weights=[weights], surfaces=[surface],
        )
        # Reference quadrature is frozen even if its source tensor changes.
        weights.zero_()

        def loss(shift: torch.Tensor) -> torch.Tensor:
            return penalty(r=[r + shift], rdu=[rdu], rdu2=[rdu2]).sum()

        shift = torch.zeros(3)
        return loss(shift), torch.func.grad(loss)(shift)

    value, gradient = evaluate(1)
    refined_value, refined_gradient = evaluate(8)
    assert value == pytest.approx(16.0)  # area 2 * ((0.5 - 0.4) / 0.05)**3
    torch.testing.assert_close(refined_value, value)
    torch.testing.assert_close(refined_gradient, gradient)


def test_update_strategy_is_frozen_and_scales_loss_and_gradient():
    class Weights(UpdateStrategy):
        calls = 0
        next_weight = 3.0

        def constraint_weights(self, updater: BaseUpdater, gradient: torch.Tensor) -> dict[str, float]:
            self.calls += 1
            # Strategies can inspect raw terms before coefficients are assigned.
            updater.closure(updater.part.get_variables(), return_list=True)
            return {name: self.next_weight for name in updater.constraints_funcs}

    strategy = Weights()
    updater = make_shape_updater(update_strategy=strategy)
    updater.add_constraints(MinRadius(radius=0.5))
    updater.reinitialize(gradient=torch.cat(updater.part.get_parameters()))
    trial = torch.zeros(updater.part.num_variables)

    def expected(values: torch.Tensor) -> torch.Tensor:
        objectives, penalties = updater.closure(values, return_list=True)
        return sum(objectives) + 3 * sum(penalties)

    torch.testing.assert_close(updater.closure(trial), expected(trial))
    torch.testing.assert_close(
        torch.func.jacrev(updater.closure)(trial), torch.func.jacrev(expected)(trial),
    )
    strategy.next_weight = 7.0
    updater.closure(trial)
    assert strategy.calls == 1
    assert updater.constraint_weights == {"MinRadius_0": 3.0}
    updater.reinitialize(gradient=torch.cat(updater.part.get_parameters()))
    assert strategy.calls == 2
    assert updater.constraint_weights == {"MinRadius_0": 7.0}


@pytest.mark.parametrize("weight", [-1.0, float("nan"), float("inf")])
def test_fixed_update_rejects_invalid_configured_weight(weight):
    with pytest.raises(ValueError, match="Fixed penalty weight"):
        FixedUpdate(weight)


def test_fixed_step_lengths_do_not_depend_on_update_direction_or_gradient():
    updater = make_shape_updater()
    assert isinstance(updater.update_strategy, AdaptiveShapeUpdate)
    for scale, direction in ((1.0, 1.0), (100.0, -1.0), (0.0, 1.0)):
        updater.reinitialize(gradient=scale * torch.cat(updater.part.get_parameters()))
        updater.update_variables(torch.full((updater.part.num_variables,), direction))
        for step in updater._max_step_length:
            torch.testing.assert_close(step, torch.full_like(step, 0.05))
    assert not hasattr(updater, "_delta_control_points_previous")


def test_adaptive_shape_update_probe_restore_solve_and_restart(tmp_path: Path):
    strategy = AdaptiveShapeUpdate()
    updater = make_shape_updater(update_strategy=strategy)
    updater.objective_value = 1.0
    updater.add_constraints(MinRadius(radius=0.5))
    before = updater.part.get_parameters()
    gradient = 3 * torch.cat(before)
    updater.reinitialize(gradient=gradient)
    for actual, expected in zip(updater.part.get_parameters(), before):
        torch.testing.assert_close(actual, expected, rtol=0, atol=0)
    native = next(iter(updater.obj_funcs.values())).history.gradient
    torch.testing.assert_close(native, gradient[:3], rtol=0, atol=0)
    zero = torch.zeros(updater.part.num_variables)
    penalty_before = updater.closure(zero, return_list=True)[1][0]
    state = {name: dict(record) for name, record in strategy.state.items()}
    snapshot = updater.history_data()
    assert snapshot["constraint_weights"] == updater.constraint_weights
    assert snapshot["update_strategy_state"]["tolerance"] == strategy.tolerance
    assert snapshot["update_strategy_state"]["penalties"]["MinRadius_0"] == {"peak_z": state["MinRadius_0"]["violation"]}
    assert strategy.state == state
    change = updater.update()
    assert updater.history_data()["iterations"] == updater.iteration_total > 0
    assert torch.isfinite(change).all()
    assert updater.closure(change, return_list=True)[1][0] < penalty_before
    penalty = "MinRadius_0"
    assert updater.constraint_weights[penalty] == state[penalty]["initial_weight"]
    assert strategy.state[penalty]["initial_weight"] == state[penalty]["initial_weight"]
    for actual, original in zip(updater.part.get_parameters(), before, strict=True):
        torch.testing.assert_close(actual, original, rtol=0, atol=0)
    updater.update_variables(change)
    manager = Updaters(updaters={"body": updater})
    manager.save(str(tmp_path), 1)
    resumed_strategy = AdaptiveShapeUpdate()
    resumed = make_shape_updater(update_strategy=resumed_strategy)
    resumed.add_constraints(MinRadius(radius=0.5))
    Updaters(updaters={"body": resumed}).load(str(tmp_path), 1)
    assert resumed_strategy.state == strategy.state


def test_shape_update_map_has_the_correct_jacobian_at_zero():
    updater = make_shape_updater()
    original = updater.part.get_parameters()
    surface = updater.surface_interfaces[0]

    def mapped(change):
        updater.part.set_parameters(original)
        updater.part.update_variables(change, updater._max_step_length)
        return surface.get_surface_parameters().flatten()

    zero = torch.zeros(updater.part.num_variables)
    jacobian = torch.func.jacrev(mapped)(zero)
    torch.testing.assert_close(jacobian[:, :3], torch.eye(3) * (2 / torch.pi) * 0.05)
    assert torch.isfinite(torch.func.hessian(lambda change: mapped(change).sum())(zero)).all()
    torch.testing.assert_close(mapped(zero), original[0])
    updater.part.set_parameters(original)


def test_failed_geometry_probe_restores_the_original_control_points():
    class InvalidTrial(MinRadius):
        def __call__(self, r, rdu, rdu2, *args, **kwargs):
            if r[0][0, 0] != 0.2:
                raise ValueError("Invalid trial geometry")
            return super().__call__(r, rdu, rdu2, *args, **kwargs)

    updater = make_shape_updater(update_strategy=AdaptiveShapeUpdate())
    updater.objective_value = 1.0
    updater.add_constraints(InvalidTrial(radius=0.5))
    before = updater.part.get_parameters()
    with pytest.raises(ValueError, match="Invalid trial geometry"):
        updater.reinitialize(gradient=3 * torch.cat(before))
    for actual, expected in zip(updater.part.get_parameters(), before):
        torch.testing.assert_close(actual, expected, rtol=0, atol=0)


def test_step_strategy_gets_native_gradient_and_is_frozen_in_inner_solve():
    class SelectedStep(AdaptiveShapeUpdate):
        observed = None
        calls = 0

        def step_lengths(self, updater, parameters, maximum, gradient):
            self.calls += 1
            if gradient is not None:
                self.observed = gradient.clone()
            return super().step_lengths(updater, parameters, maximum / 4, gradient)

    strategy = SelectedStep()
    updater = make_shape_updater(update_strategy=strategy)
    gradient = torch.tensor([120.0, -900.0, 35.0, 0.0, 0.0, 0.0])
    updater.reinitialize(gradient=gradient)
    assert strategy.calls == 2  # initial setup and first outer observation
    torch.testing.assert_close(strategy.observed, gradient, rtol=0, atol=0)
    trial = torch.zeros(updater.part.num_variables)
    updater.closure(trial)
    torch.func.jacrev(updater.closure)(trial)
    updater.update_variables(trial)
    assert strategy.calls == 2
    for step in updater._max_step_length:
        torch.testing.assert_close(step, torch.full_like(step, 0.0125))
    # A new control-point layout is handled by the next strategy evaluation.
    updater.surface_interfaces[0].points = torch.cat((updater.surface_interfaces[0].points, torch.ones(1, 3)))
    updater.reinitialize(gradient=torch.ones(updater.part.num_variables))
    assert updater._max_step_length[0].shape == (2,)
    assert strategy.calls == 3


@pytest.mark.parametrize("curvature", [-3.0, 3.0])
def test_shape_inner_solver_uses_curvature_and_keeps_fixed_surface(curvature):
    updater = make_shape_updater()
    active, fixed = updater.surface_interfaces
    # Two high-fidelity observations of J=curvature/2 * ||theta||^2.
    updater.reinitialize(gradient=curvature * torch.cat(updater.part.get_parameters()))
    active.points += 0.01
    updater.reinitialize(gradient=curvature * torch.cat(updater.part.get_parameters()))
    objective = next(iter(updater.obj_funcs.values()))
    assert objective.history.history_size == 1
    before = active.points.clone()
    fixed_before = fixed.points.clone()
    trial = updater.part.get_variables().detach().clone()
    loss_before = updater.closure(trial)
    direction = updater.update()
    loss_after = updater.closure(direction)
    assert torch.isfinite(torch.func.jacrev(updater.closure)(direction)).all()
    assert loss_after < loss_before
    assert objective.history.history_size == 1  # inner evaluations never add pairs
    assert updater.optimizer.history is not objective.history
    assert objective.history.update_method == "sr1"
    assert updater.optimizer.history.update_method == "bfgs"
    eigenvalues = torch.linalg.eigvalsh(torch.func.hessian(objective.history)(before.flatten()))
    if curvature < 0:
        assert eigenvalues.min() < 0
    if curvature > 0:
        assert updater.optimizer.history.history_size > 0
    updater.update_variables(direction)
    assert curvature * active.points.square().sum() < curvature * before.square().sum()
    torch.testing.assert_close(fixed.points, fixed_before)


def test_updater_manager_persists_independent_objective_history(tmp_path: Path):
    updater = make_shape_updater()
    for value in (0.0, 0.01):
        updater.surface_interfaces[0].points += value
        updater.reinitialize(gradient=3 * torch.cat(updater.part.get_parameters()))
    manager = Updaters(updaters={"body": updater})
    manager.save(str(tmp_path), 3)
    restored = make_shape_updater()
    resumed = Updaters(updaters={"body": restored})
    resumed.load(str(tmp_path), 3)
    original_model = next(iter(updater.obj_funcs.values())).history
    restored_model = next(iter(restored.obj_funcs.values())).history
    assert restored_model.history_size == 1
    torch.testing.assert_close(restored_model.point, original_model.point)
    for model in (original_model, restored_model):
        point = model.point + 0.01
        model.observe(point, 3 * point, model._layout)
    probe = original_model.point + 0.02
    torch.testing.assert_close(restored_model(probe), original_model(probe))


def test_default_material_objective_preserves_reciprocal_formula():
    objective = Sensitivity()
    point, gradient, step = torch.tensor([0.2, 0.5]), torch.tensor([2.0, -3.0]), torch.ones(2)
    objective.initialize(gradient=gradient, cps0=point, step_length=step)
    trial = point + torch.tensor([0.1, -0.2])
    expected = (1 / 0.9 - 1) * 2 + (1 / -0.8 + 1) * -3
    assert float(objective(trial)) == pytest.approx(expected)
    torch.testing.assert_close(torch.func.jacrev(objective)(point), gradient)


def make_simp_material() -> SIMP_BSPFieldMaterials:
    material = SIMP_BSPFieldMaterials(
        mumax=1.0, kappamax=10.0, simp_ratio_min=0.01,
        bounding_box=[0.0, 2.0, 0.0, 2.0, 0.0, 2.0],
        simp_field_resolution=1.0, degree=1,
        material_parameters=MaterialModels.NeoHookeanLnJParams(mu=1.0, kappa=10.0),
        part_name="body",
    )
    material._name = "solid"
    material.initialize()
    return material


def test_simp_voxel_obj_keeps_cavity_faces_and_applies_strict_threshold(tmp_path):
    import pyvista as pv

    material = make_simp_material()
    controls = torch.ones_like(material.get_parameters()[0]).reshape(3, 3, 3)
    controls[1, 1, 1] = -1
    material.set_parameters([controls])
    material.export(tmp_path, mode="voxel_obj", voxel_size=0.7, threshold=0.5)
    mesh = pv.read(tmp_path / "voxels.obj")
    assert mesh.regular_faces.shape == (54 + 6, 4)
    assert mesh.n_open_edges == 0
    assert mesh.volume == pytest.approx(26 * (2 / 3) ** 3)

    material.set_parameters([torch.zeros_like(controls)])
    with pytest.raises(ValueError, match="No voxel"):
        material.export(tmp_path / "empty", mode="voxel_obj", threshold=0.5)
    assert not (tmp_path / "empty" / "voxels.obj").exists()


@pytest.mark.parametrize("kind", ["geometry", "materials"])
def test_custom_update_strategy_can_retry_from_the_same_origin(kind):
    class Retry(FixedUpdate):
        def solve_update(self, updater, origin):
            first = updater.solve_subproblem(origin)
            optimizer = updater.optimizer
            second = updater.solve_subproblem(origin)
            assert updater.optimizer is not optimizer
            torch.testing.assert_close(second, first, rtol=0, atol=0)
            # A strategy can return its own selection without committing either trial.
            self.selected = first * 0.5
            return self.selected

    strategy = Retry()
    if kind == "geometry":
        updater = make_shape_updater(update_strategy=strategy)
    else:
        updater = UpdaterSIMPMaterial(update_strategy=strategy)
        updater.bind_target(make_simp_material())
        updater.add_objective_function(Sensitivity())
        updater.initialize()
    updater.max_step_iter = 1
    before = [p.clone() for p in updater.target.get_parameters()]
    updater.reinitialize(gradient=torch.cat(before).flatten())
    assert updater.optimizer is None
    change = updater.update()
    assert updater.iteration_total == 2
    assert updater.solve_count == 2
    torch.testing.assert_close(change, strategy.selected)
    assert change.abs().max() > 0
    for actual, expected in zip(updater.target.get_parameters(), before, strict=True):
        torch.testing.assert_close(actual, expected)


def test_material_inner_solver_and_restart(tmp_path: Path):
    material = make_simp_material()
    updater = UpdaterSIMPMaterial(
        max_step_iter=5, max_step_length=0.2,
        update_strategy=FixedUpdate(3.0),
    )
    updater.bind_target(material)
    objective = QuadraticSensitivity(memory_size=2)
    updater.add_objective_function(objective)
    updater.add_constraints(updater.objectivefuncs.boundarys.MinValue(xmin=-100.0))
    updater.initialize()
    for shift in (0.0, 0.01):
        material._cps += shift
        updater.reinitialize(gradient=3 * material.get_design_values())
    assert objective.history.history_size == 1
    before = material.get_design_values().clone()
    direction = updater.update()
    assert torch.isfinite(direction).all()
    assert updater.closure(direction) < updater.closure(torch.zeros_like(direction))
    updater.update_variables(direction)
    assert updater.constraint_weights == {"MinValue_0": 3.0}
    torch.testing.assert_close(updater._max_step_length, torch.full_like(updater._max_step_length, 0.2))
    assert material.get_design_values().square().sum() < before.square().sum()
    manager = Updaters(updaters={"solid": updater})
    manager.save(str(tmp_path), 2)
    resumed_objective = QuadraticSensitivity(memory_size=2)
    updater.obj_funcs["QuadraticSensitivity_0"] = resumed_objective
    manager.load(str(tmp_path), 2)
    assert resumed_objective.history.history_size == 1
    torch.testing.assert_close(resumed_objective.history.point, before)


def test_original_objectives_are_independent_of_quadratic_history():
    import inspect

    assert not inspect.signature(ShapeDerivative).parameters
    assert not inspect.signature(Sensitivity).parameters
    assert not hasattr(ShapeDerivative(), "history")
    assert not hasattr(Sensitivity(), "history")


def test_shape_first_observation_matches_original_linear_model():
    updater = make_shape_updater()
    quadratic = next(iter(updater.obj_funcs.values()))
    linear = ShapeDerivative()
    surfaces = updater.surface_interfaces
    r, _, _ = updater.part.get_geometry_values()
    gradient = torch.arange(1.0, 7.0)
    for objective in (linear, quadratic):
        objective.initialize(gradient=gradient, r0=r, surfaces=surfaces)
    surfaces[0].points += torch.tensor([[0.01, -0.02, 0.03]])
    torch.testing.assert_close(quadratic(r), linear(r))
    assert quadratic.history.history_size == 0


def test_fea_gradient_reaches_shape_history_without_normalization(monkeypatch):
    """Outer splitting, Part slicing and proxy evaluation preserve raw g."""
    updater = make_shape_updater()
    quadratic = next(iter(updater.obj_funcs.values()))
    geometry = GeometryParams()
    leading = BoundaryPart()
    leading.add_surface_interface(ControlSurface(torch.tensor([[1.0, 2.0, 3.0]])))
    geometry.add_interface(leading, name="leading")
    geometry.add_interface(updater.part, name="body")
    params = Params(geometry, FEAParams(), MaterialsParams())
    manager = Updaters(params=params, updaters={"body": updater})
    # Exercise the real reinitialization path without moving the trial design.
    monkeypatch.setattr(updater, "update", lambda: torch.zeros(updater.part.num_variables))
    objective = ObjectiveFunction()
    controller = SimpleNamespace(
        params=params, updater=manager, objfun=objective,
        _detach_recursive=Controller._detach_recursive,
    )
    monkeypatch.setattr(morphopt, "controller", controller)
    first = torch.tensor([120.0, -900.0, 35.0])
    second = torch.tensor([240.0, -600.0, 55.0])
    step = (second - first) / 100000.0
    for index, gradient in enumerate((first, second)):
        if index:
            updater.surface_interfaces[0].points += step.reshape(1, 3)
        raw = torch.cat((torch.tensor([9e6, -7e6, 3e6]), gradient, torch.zeros(3)))
        source = raw.clone()
        solver = SimpleNamespace(get_sensitivity=lambda **kwargs: raw)
        objective.fe = SimpleNamespace(assembly=object(), definition=object())
        monkeypatch.setattr("torchfea.StaticSensitivityAnalyzer", lambda *args: solver)
        gradients = objective.sensitivity_analysis(params)
        torch.testing.assert_close(gradients["geometry"], source, rtol=0, atol=0)
        manager.update(gradients, objective_value=4.0)
        assert updater.objective_value == 4.0
        torch.testing.assert_close(quadratic.history.gradient, gradient, rtol=0, atol=0)
        torch.testing.assert_close(quadratic.gradient[0].flatten(), gradient, rtol=0, atol=0)
        torch.testing.assert_close(raw, source, rtol=0, atol=0)
    assert quadratic.history.history_size == 1
    torch.testing.assert_close(quadratic.history.hessian_product(step), second - first)
    delta = torch.tensor([0.001, -0.002, 0.003])
    updater.surface_interfaces[0].points += delta.reshape(1, 3)
    expected = second @ delta + 0.5 * (delta @ quadratic.history.hessian_product(delta))
    assert float(quadratic([])) == pytest.approx(float(expected))


def test_lbfgs_shared_history_converges_on_rosenbrock():
    def loss(point):
        return (1 - point[0]) ** 2 + 100 * (point[1] - point[0] ** 2) ** 2

    optimizer = BaseUpdater.Optimizer.LBFGS(loss, num_limit=5)
    point = torch.tensor([-1.2, 1.0])
    gradient = None
    for _ in range(150):
        before = float(loss(point))
        alpha, direction, gradient = optimizer.step(point, gradient)
        point = point + alpha * direction
        assert float(loss(point)) <= before + 1e-14
        assert optimizer.history.history_size <= 5
        if float(loss(point)) < 1e-14:
            break
    torch.testing.assert_close(point, torch.ones(2), atol=1e-6, rtol=0)


def test_inner_steps_reuse_values_only_within_the_current_solve():
    class CountingUpdater(BaseUpdater):
        max_step_iter = 3
        _lbfgs_memory_pairs = 3
        _status_log_interval = 10
        _low_step_length_tolerance = 1e-12
        _low_step_length_iteration_limit = 5
        update_kind = "test"

        def closure(self, point, return_list=False):
            self.calls += 1
            return (self.scale * (point - 3).square().sum()).reshape(1)

    updater = CountingUpdater()
    origin = torch.tensor([0.0])
    for scale in (1., 4.):
        updater.scale = scale
        updater.calls = 0
        # Both solves start at the same point with different objective weights.
        actual = updater.solve_subproblem(origin, iterations=2)
        assert updater.calls == 5  # initial value/gradient, two trials and two gradients
        torch.testing.assert_close(actual, torch.tensor([3.]))
        torch.testing.assert_close(updater.optimizer.accepted_value.reshape(()), torch.tensor(0.))


def test_lbfgs_discards_negative_pairs_and_failed_search(monkeypatch):
    optimizer = BaseUpdater.Optimizer.LBFGS(lambda point: -point.square().sum())
    point = torch.tensor([1.0, 2.0])
    gradient = None
    for _ in range(3):
        alpha, direction, gradient = optimizer.step(point, gradient)
        point = point + alpha * direction
        assert optimizer.history.history_size == 0
        torch.testing.assert_close(optimizer.history.point, point)
    monkeypatch.setattr(
        optimizer, "_LineSearchBacktracking",
        lambda **kwargs: (0.0, kwargs["obj0"]),
    )
    alpha, direction, unchanged_gradient = optimizer.step(point, gradient)
    assert alpha == 0
    assert not direction.any()
    assert optimizer.history.point is None
    torch.testing.assert_close(unchanged_gradient, gradient)


def test_lbfgs_at_stationary_point_has_no_spurious_pair():
    optimizer = BaseUpdater.Optimizer.LBFGS(lambda point: point.square().sum())
    point = torch.zeros(3)
    alpha, direction, gradient = optimizer.step(point)
    assert alpha == 0
    assert not direction.any()
    assert not gradient.any()
    assert optimizer.history.history_size == 0


@pytest.mark.parametrize("scale", [1e-14, 1.0, 1e14])
def test_lbfgs_first_trial_uses_variable_units_and_preserves_raw_gradients(scale, monkeypatch):
    def loss(point):
        return scale * (3 * (point[0] - 2).square() + 2 * (point[1] + 1).square())

    optimizer = BaseUpdater.Optimizer.LBFGS(loss)
    point = torch.zeros(2)
    source = torch.func.grad(loss)(point)
    gradient = source.clone()
    searches = []
    search = optimizer._LineSearchBacktracking

    def observe_search(**kwargs):
        searches.append(kwargs)
        return search(**kwargs)

    monkeypatch.setattr(optimizer, "_LineSearchBacktracking", observe_search)
    alpha, direction, next_gradient = optimizer.step(point, gradient)
    torch.testing.assert_close(direction, -source, rtol=0, atol=0)
    torch.testing.assert_close(searches[0]["dx"], source, rtol=0, atol=0)
    torch.testing.assert_close(gradient, source, rtol=0, atol=0)
    assert searches[0]["alpha0"] * source.abs().max().item() == pytest.approx(1.0)
    moved = point + alpha * direction
    assert moved.abs().max() == pytest.approx(1.0)
    assert loss(moved) < loss(point)
    torch.testing.assert_close(next_gradient, torch.func.grad(loss)(moved))
    assert optimizer.history.history_size == 1


def test_lbfgs_iterates_are_independent_of_a_positive_objective_scale():
    paths = []
    for scale in (1e-14, 1.0, 1e14):
        hessian = torch.tensor([[4.0, 1.0], [1.0, 3.0]])
        target = torch.tensor([3.0, -2.0])

        def loss(point):
            delta = point - target
            return scale * (delta @ hessian @ delta) / 2

        optimizer = BaseUpdater.Optimizer.LBFGS(loss)
        point, gradient = torch.tensor([-1.0, 2.0]), None
        path = []
        for _ in range(5):
            alpha, direction, gradient = optimizer.step(point, gradient)
            point = point + alpha * direction
            path.append(point.clone())
        paths.append(torch.stack(path))
    for path in paths[1:]:
        torch.testing.assert_close(path, paths[0], rtol=1e-10, atol=1e-10)


@pytest.mark.parametrize("scale", [1e-14, 1.0, 1e14])
def test_shape_update_moves_small_objectives_within_the_same_physical_step_limit(scale):
    updater = make_shape_updater()
    gradient = scale * torch.tensor([-2.0, 1.0, -0.5, 0.0, 0.0, 0.0])
    original = gradient.clone()
    updater.reinitialize(gradient=gradient)
    active, fixed = updater.surface_interfaces
    anchor, fixed_anchor = active.points.clone(), fixed.points.clone()
    variables = updater.update()
    updater.update_variables(variables)
    displacement = (active.points - anchor).abs().max().item()
    assert 0.025 <= displacement < 0.05
    torch.testing.assert_close(fixed.points, fixed_anchor, rtol=0, atol=0)
    torch.testing.assert_close(gradient, original, rtol=0, atol=0)
    objective = next(iter(updater.obj_funcs.values()))
    torch.testing.assert_close(objective.gradient[0].flatten(), original[:3], rtol=0, atol=0)


def test_shape_update_checks_displacement_instead_of_the_line_search_multiplier(monkeypatch):
    updater = make_shape_updater()
    updater.max_step_iter = 15
    updater.reinitialize(gradient=torch.ones(updater.part.num_variables))

    def step(x_now, gk_now, *, obj_now):
        return 1e-12, torch.full_like(x_now, 1e12), torch.ones_like(x_now)

    monkeypatch.setattr(updater.Optimizer.LBFGS, "step", staticmethod(step))
    variables = updater.update()
    assert updater.iteration_total == 15
    torch.testing.assert_close(variables, torch.full_like(variables, 15))


def test_material_update_checks_displacement_instead_of_the_line_search_multiplier(monkeypatch):
    material = make_simp_material()
    updater = UpdaterSIMPMaterial(max_step_iter=15, max_step_length=0.2)
    updater.bind_target(material)
    updater.add_objective_function(Sensitivity())
    updater.initialize()
    updater.reinitialize(gradient=3 * material.get_design_values())
    initial = material.get_variables().clone()

    def step(x_now, gk_now, *, obj_now):
        return 1e-12, torch.full_like(x_now, 1e12), torch.ones_like(x_now)

    monkeypatch.setattr(updater.Optimizer.LBFGS, "step", staticmethod(step))
    variables = updater.update()
    assert updater.iteration_total == 15
    torch.testing.assert_close(
        variables - initial, torch.full_like(variables, 15), rtol=0, atol=1e-5,
    )


def test_controller_passes_evaluated_objective_before_geometry_update(monkeypatch):
    geometry = {"value": 3.0}
    gradient = torch.tensor([120.0, -900.0, 35.0])
    gradients = {"geometry": gradient}
    observations = []

    def objective():
        observations.append(("objective", geometry["value"]))
        return torch.tensor(geometry["value"], requires_grad=True)

    def update(*, gradients, objective_value):
        observations.append(("update", objective_value))
        assert gradients["geometry"] is gradient

    def commit():
        observations.append(("commit",))
        geometry["value"] = 100.0

    def save_geometry(*, foldpath, iteration):
        assert Path(foldpath).name == "log"
        observations.append(("geometry", iteration, geometry["value"]))

    objective_provider = ObjectiveFunction()
    objective_provider.sensitivity_analysis = lambda **kwargs: gradients
    objective_provider.objective_function = objective
    controller = SimpleNamespace(
        history=SimpleNamespace(iteration=0), path_result="/tmp/test-objective", pools=None,
        params=SimpleNamespace(
            geometry=SimpleNamespace(save=save_geometry),
            reinitialize=lambda **kwargs: None,
            create_feamodel=lambda **kwargs: object(),
        ),
        solver=SimpleNamespace(reinitialize=lambda **kwargs: None, solve=lambda: {}),
        updater=SimpleNamespace(
            reinitialize=lambda **kwargs: None, update=update, update_variables=commit,
        ),
        objfun=objective_provider,
    )
    monkeypatch.setattr("morphopt.postprocess.snapshots.capture_design",
                        lambda params: geometry.copy())
    loss, *_, design_snapshot = Controller.step(controller)
    assert design_snapshot == {"value": 3.0}
    assert geometry["value"] == 100.0
    assert loss.item() == 3.0
    assert objective_provider.history_data()["objective"] == 3.0
    assert observations == [("geometry", 0, 3.0), ("objective", 3.0), ("update", 3.0), ("commit",)]

    observations.clear()
    controller.history.iteration = 1
    Controller.step(controller)
    assert observations == [("objective", 100.0), ("update", 100.0), ("commit",)]


def test_pointwise_shape_policy_preserves_native_objective_and_resets_between_policies():
    updater = make_shape_updater(update_strategy=SensitivityShapeUpdate())
    penalty = MinRadius(radius=0.5)
    updater.add_constraints(penalty)
    gradient = torch.tensor([2., 0., 0., 0., 0., 0.])
    source = gradient.clone()
    updater.reinitialize(gradient=gradient)
    assert updater.constraint_weights == {"MinRadius_0": 1.0}
    torch.testing.assert_close(penalty.sample_weights[0], torch.tensor([2.]))
    torch.testing.assert_close(penalty.sample_weights[1], torch.tensor([1.]))
    torch.testing.assert_close(penalty.area_weights[0], torch.tensor([1.]))
    objective = next(iter(updater.obj_funcs.values()))
    torch.testing.assert_close(objective.history.gradient, source[:3], rtol=0, atol=0)
    original = [value.clone() for value in penalty.sample_weights]
    change = updater.update()
    assert torch.isfinite(change).all()
    for actual, expected in zip(penalty.sample_weights, original):
        torch.testing.assert_close(actual, expected, rtol=0, atol=0)
    torch.testing.assert_close(gradient, source, rtol=0, atol=0)
    updater.update_strategy = FixedUpdate(3.0)
    updater.reinitialize(gradient=gradient)
    assert penalty.sample_weights is None
    assert updater.constraint_weights == {"MinRadius_0": 3.0}
    torch.testing.assert_close(penalty.integration_weights[0], torch.tensor([1.]))
