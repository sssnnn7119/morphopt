"""Fairness owns thresholds, reference state and extensible surface dispatch."""

from types import SimpleNamespace

import morphopt
import pytest
import torch

from morphopt.constants import CONSTANT
from morphopt.shapeopt.barriers import PolynomialBarrier
from morphopt.shapeopt.objectivefuncs.surfacefairness import Fairness
from morphopt.shapeopt.surfaces.base_surface import BaseSurface
from morphopt.shapeopt.surfaces.bsp_surface import BspSurface
from morphopt.shapeopt.surfaces.cpgeo_surface import CPGEOSurface


FAIRNESS = CONSTANT.KERNEL.SHAPE_CONSTRAINTS.FAIRNESS


class AnalyticCPGEOSurface(CPGEOSurface):
    """Supply prescribed patch derivatives for the analytic penalty tests."""


@Fairness.visit.register(AnalyticCPGEOSurface)
def visit_analytic_cpgeo(self, surface, rdu, rdu2):
    return self._cpgeo_penalty


@pytest.fixture(autouse=True)
def geometry_dtype():
    previous = torch.get_default_dtype()
    torch.set_default_dtype(torch.float64)
    yield
    torch.set_default_dtype(previous)


@pytest.fixture
def surfaces():
    return [factory.initialize_cylinder(r0=2, length=12, seed_size=1.5)
            for factory in (BspSurface, AnalyticCPGEOSurface)]


def patch_geometry(count=2):
    r = torch.zeros(count, 3)
    rdu = torch.tensor([[1., 0.], [0., 1.], [0., 0.]]).expand(count, -1, -1).clone()
    rdu2 = torch.zeros(count, 3, 2, 2)
    rdu2[:, 2, 0, 0] = 0.9**0.5
    weight = torch.arange(1, count + 1, dtype=r.dtype)
    return r, rdu, rdu2, weight


def bind(penalty, surfaces, count=2):
    r, rdu, rdu2, weight = patch_geometry(count)
    penalty.initialize(
        [r] * len(surfaces), [rdu] * len(surfaces), [rdu2] * len(surfaces),
        [weight] * len(surfaces), surfaces=surfaces,
    )
    return r, rdu, rdu2, weight


@pytest.mark.parametrize("index,power", [(0, 3), (1, 3)])
def test_curvature_penalty_matches_an_analytic_patch(surfaces, index, power):
    penalty = Fairness(max_curvature=1.0)
    r, rdu, rdu2, weight = bind(penalty, [surfaces[index]])
    actual = penalty([r], [rdu], [rdu2])
    # Principal curvatures are sqrt(0.9) and zero. The barrier argument is 0.5.
    torch.testing.assert_close(actual, weight.sum() * 0.5**power)
    relaxed = Fairness(max_curvature=2)
    bind(relaxed, [surfaces[index]])
    assert relaxed([r], [rdu], [rdu2]) == 0
    for surface in surfaces:
        assert not any(hasattr(surface, name) for name in (
            "MaxC", "MaxR", "MaxFF", "barrier_function", "rr_compensation",
            "get_penalty_fairness", "_geofair_data",
        ))


def test_bsp_nonorthogonality_uses_the_fixed_point_two_limit(surfaces):
    penalty = Fairness()
    r, rdu, rdu2, weight = bind(penalty, surfaces)
    rdu[:, :, 1] = torch.tensor([0.18**0.5, 0.82**0.5, 0.])
    rdu2 = torch.zeros_like(rdu2)
    value = penalty([r, r], [rdu, rdu], [rdu2, rdu2])
    torch.testing.assert_close(value, weight.sum() * 0.5**3)


def test_cpgeo_stretch_ratio_includes_shear_and_has_a_dead_zone(surfaces):
    penalty = Fairness()
    r, tangents, second, weight = bind(penalty, [surfaces[1]], count=5)
    second.zero_()
    tangents[:, 0, 0] = torch.tensor([1., 1.5, 2., 3., 1.])
    tangents[-1, 0, 1] = 1.  # Unit shear has K = (3 + sqrt(5)) / 2.
    tangents.requires_grad_()

    def evaluate(du):
        return penalty([r], [du], [second])

    shear_ratio = (3 + 5**0.5) / 2
    expected = weight[3] * 2**3 + weight[4] * ((shear_ratio - 2) / 0.5)**3
    torch.testing.assert_close(evaluate(tangents), expected)
    torch.testing.assert_close(evaluate(-4 * tangents), expected)
    grad, = torch.autograd.grad(evaluate(tangents), tangents)
    torch.testing.assert_close(grad[:3], torch.zeros_like(grad[:3]))
    assert torch.autograd.gradcheck(evaluate, (tangents,))
    assert torch.autograd.gradgradcheck(evaluate, (tangents,), eps=1e-8)


def test_reference_compensation_is_private_to_each_penalty(surfaces):
    first, second = Fairness(), Fairness()
    r, rdu, rdu2, weight = bind(first, surfaces, count=2)
    bind(second, surfaces, count=3)
    expected = first([r, r], [rdu, rdu], [rdu2, rdu2])
    # Rebinding another visitor must not resize or overwrite this visitor's state.
    torch.testing.assert_close(first([r, r], [rdu, rdu], [rdu2, rdu2]), expected)
    with pytest.raises(ValueError, match="sampling grid"):
        bind(first, surfaces, count=4)
    assert first._compensation[0].shape == (4, 2)
    assert second._compensation[0].shape == (4, 3)
    assert weight.shape == (2,)


def test_bsp_metric_variation_halfway_through_activation_band(surfaces):
    r, rdu, rdu2, weight = patch_geometry()
    reference_second = torch.zeros_like(rdu2)
    length = (2 * surfaces[0].model.size[0] * surfaces[0].init_size) ** 2
    current_second = torch.zeros_like(rdu2)
    midpoint = (1 + FAIRNESS.ACTIVATION_RATIO) / 2 * FAIRNESS.METRIC_VARIATION_LIMIT
    current_second[:, 0, 0, 0] = 0.5 * (midpoint * length)**0.5
    penalty = Fairness()
    penalty.initialize([r] * 2, [rdu] * 2, [reference_second] * 2, [weight] * 2, surfaces=surfaces)
    torch.testing.assert_close(penalty([r] * 2, [rdu] * 2, [current_second] * 2), weight.sum() * 0.5**3)


def test_bsp_initial_variation_compensation_is_pointwise_and_frozen(surfaces, tmp_path):
    surface = surfaces[0]
    r, du, _, weights = patch_geometry(count=4)
    lu, lv = ((2 * n * surface.init_size)**2 for n in surface.model.size)
    lengths = du.new_tensor([lu, lv, lu, lv])[:, None]
    # Each derivative has a different set of over-limit samples.
    limit = FAIRNESS.METRIC_VARIATION_LIMIT
    initial = torch.tensor([[0., 0.9, 1.25, 3.2]]) * limit
    initial = torch.cat([initial.roll(i, 1) for i in range(4)])
    derivatives = torch.zeros(4, 3, 2, 2)
    for row, (axis, d) in enumerate(((0, 0), (0, 1), (1, 0), (1, 1))):
        derivatives[:, axis, axis, d] = (initial[row] * lengths[row]).sqrt() / 2
        derivatives[:, axis, d, axis] = derivatives[:, axis, axis, d]

    def bind_at(term, second):
        term.initialize([r], [du], [second], [weights], surfaces=[surface])

    penalty = Fairness()
    bind_at(penalty, derivatives)
    measured = penalty._bsp_measures(du, derivatives)[2]
    expected = torch.where(initial > limit, FAIRNESS.ACTIVATION_RATIO * limit, initial)
    torch.testing.assert_close(measured * penalty._compensation[0], expected)
    penalty.save(str(tmp_path), 1)
    path, = tmp_path.glob("*.npz")
    timestamp = path.stat().st_mtime_ns

    # Doubling second derivatives quadruples the monitored variation, including
    # at points that were below the threshold on the initial cylinder.
    changed = derivatives * 2
    resumed = Fairness()
    resumed.load(str(tmp_path), 1)
    for term in (penalty, resumed):
        bind_at(term, changed)
        actual = term._bsp_measures(du, changed)[2] * term._compensation[0]
        torch.testing.assert_close(actual, 4 * expected)
        term.save(str(tmp_path), 2)
    assert path.stat().st_mtime_ns == timestamp


@pytest.mark.parametrize("has_snapshot", [False, True])
def test_missing_compensation_uses_original_bsp_on_restart(tmp_path, monkeypatch, has_snapshot):
    class Cylinder(morphopt.BoundaryPart):
        def define_surfaces(self):
            self.add_surface_interface(self.BSP.initialize_cylinder(
                r0=2, length=12, seed_size=1.5, perturbation_L=4,
            ))

    class Geometry(morphopt.GeometryParams):
        def define_interface(self):
            self.add_interface(Cylinder(), name="actuator")

    def bind_part(term, part):
        term.initialize(*part.get_geometry_values(), part.get_points_weight(),
                        surfaces=part.surfaceinterfaces, part_interface=part)

    def compress_first_ring_spacing(surface):
        points = surface.control_points.reshape(*surface.model.size, 3).clone()
        points[1, :, 2] = points[0, :, 2] + 0.25 * (points[1, :, 2] - points[0, :, 2])
        surface.control_points = points.reshape(-1, 3)

    controller = SimpleNamespace(Params=lambda: SimpleNamespace(geometry=Geometry()), path_result=tmp_path)
    monkeypatch.setattr(morphopt, "controller", controller)
    geometry = Geometry()
    geometry.initialize()
    geometry.reinitialize(iteration=0)
    part = geometry.interfaces["actuator"]
    surface, = part.surfaceinterfaces
    if has_snapshot:
        compress_first_ring_spacing(surface)
        geometry.save(str(tmp_path / "log"), iteration=0)
    original = Fairness()
    bind_part(original, part)

    compress_first_ring_spacing(surface)
    deformed = surface.control_points.clone()
    resumed = Fairness()
    resumed.load(str(tmp_path), iteration=8)
    bind_part(resumed, part)
    assert torch.equal(resumed._compensation[0], original._compensation[0])
    assert torch.equal(surface.control_points, deformed)
    assert not torch.equal(resumed._compensation[0], Fairness._bsp_compensation(
        surface, surface.get_rdu(), surface.get_rdu2(),
    ))
    resumed.save(str(tmp_path), iteration=9)
    assert (tmp_path / "initial_compensation.npz").is_file()


@pytest.mark.parametrize("index", [0, 1])
def test_visitor_retains_first_and_second_derivatives(surfaces, index):
    penalty = Fairness(max_curvature=1.0)
    selected = [surfaces[index]]
    r, rdu, rdu2, _ = bind(penalty, selected)
    before = [surface.control_points.clone() for surface in surfaces]
    def value(scale):
        return penalty([r], [rdu], [rdu2 * scale])
    scale = torch.tensor(1.0, requires_grad=True)
    assert torch.autograd.gradcheck(value, (scale,))
    assert torch.autograd.gradgradcheck(value, (scale,))
    for surface, original in zip(surfaces, before):
        torch.testing.assert_close(surface.control_points, original)


def test_one_fairness_sums_all_updatable_surfaces(surfaces):
    penalty = Fairness(max_curvature=1.0)
    r, rdu, rdu2, weight = bind(penalty, surfaces)
    torch.testing.assert_close(penalty([r, r], [rdu, rdu], [rdu2, rdu2]), weight.sum() * (0.5**3 + 0.5**3))
    surfaces[0].is_updatable = False
    bind(penalty, surfaces)
    torch.testing.assert_close(penalty([r, r], [rdu, rdu], [rdu2, rdu2]), weight.sum() * 0.5**3)
    surfaces[1].is_updatable = False
    bind(penalty, surfaces)
    zero = penalty([r, r], [rdu, rdu], [rdu2, rdu2])
    assert zero == 0 and zero.dtype == r.dtype and zero.device == r.device


def test_new_surface_handler_uses_the_existing_penalty_barrier():
    class NewSurface(BaseSurface):
        pass

    surface = NewSurface()
    surface.is_updatable = True
    penalty = Fairness(max_curvature=1.0)
    # Register a valid evaluator with the visitor; no new method is added to geometry.
    @Fairness.visit.register(NewSurface)
    def visit_new(self, surface, rdu, rdu2):
        return lambda weight, rdu, rdu2: self._integrate(
            rdu[:, 0, 0], self.max_curvature, 3, weight,
        )

    r, rdu, rdu2, weight = bind(penalty, [surface])
    calls = []
    barrier = PolynomialBarrier()

    def shared_barrier(*args, **kwargs):
        calls.append(True)
        return barrier(*args, **kwargs)

    penalty.barrier_function = shared_barrier
    assert penalty([r], [rdu], [rdu2]) > 0
    assert calls == [True]
    assert not hasattr(surface, "get_penalty_fairness")


@pytest.mark.parametrize("parameters", [
    {"max_curvature": 0}, {"max_curvature": float("nan")}, {"max_curvature": float("inf")},
])
def test_invalid_fairness_configuration_is_rejected(parameters):
    with pytest.raises(ValueError):
        Fairness(**parameters)


def test_all_surfaces_share_one_curvature_limit_and_one_weight(surfaces):
    from morphopt.optcore.updaters import BaseUpdater
    from morphopt.shapeopt.strategies import AdaptiveShapeUpdate
    class PatchUpdater(BaseUpdater):
        update_kind = "geometry"
        def __init__(self):
            super().__init__()
            self.obj_funcs = {"physical": object()}
            self.penalty = Fairness(max_curvature=1.0)
            self.add_constraints(self.penalty)
            self.data = bind(self.penalty, surfaces)
        def closure(self, x, return_list=False):
            r, rdu, rdu2, _ = self.data
            values = [rdu2 * (1 + 0.1*x[0]), rdu2 * (1 + 0.1*x[3])]
            return [-x[0] - 2*x[3]], [self.penalty([r, r], [rdu, rdu], values)]
    updater = PatchUpdater()
    updater.objective_value = 1.0
    x = torch.zeros(6)
    jacobian = torch.func.grad(lambda x: updater.closure(x, True)[1][0])(x)
    assert jacobian[0] > 0 and jacobian[3] > 0
    weights = AdaptiveShapeUpdate().constraint_weights(updater, torch.tensor([-1., 0, 0, -2., 0, 0]))
    assert list(weights) == list(updater.constraints_funcs) and len(weights) == 1
    updater.penalty.max_curvature = 2.0
    assert updater.closure(x, True)[1][0] == 0
    torch.testing.assert_close(torch.func.grad(lambda x: updater.closure(x, True)[1][0])(x), torch.zeros(6))


def test_public_fairness_constructor_only_exposes_curvature():
    import inspect
    assert set(inspect.signature(Fairness).parameters) == {"max_curvature"}
    assert Fairness().max_curvature == FAIRNESS.CURVATURE_LIMIT


def test_cpgeo_quadrature_area_and_pointwise_weights(monkeypatch):
    import numpy as np

    surface = CPGEOSurface.initialize_Sphere(r0=2, seed_size=0.7)
    surface.pre_load()
    penalty = Fairness()
    points, du, second = surface.get_r(), surface.get_rdu(), surface.get_rdu2()
    weights = surface.get_points_weight()
    penalty.initialize([points], [du], [second], [weights], surfaces=[surface])
    captured = []

    def integrate(weight, rdu, rdu2):
        captured.append(weight)
        return weight.sum()

    monkeypatch.setattr(penalty, "_cpgeo_penalty", integrate)
    area = penalty([points], [du], [second])
    assert len(captured[-1]) == 3 * len(surface.preload_data.faces)
    assert (captured[-1] > 0).all()
    reference, faces = surface.model.sample_reference_mesh(seed_size=0.15, smoothing_sweeps=1)
    positions = surface.model.evaluate_reference(reference)
    triangles = positions[faces]
    sampled_area = .5 * np.linalg.norm(np.cross(
        triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0],
    ), axis=1).sum()
    torch.testing.assert_close(area, area.new_tensor(sampled_area), rtol=.03, atol=0)
    penalty.set_sample_weights([torch.full_like(weights, 2)])
    torch.testing.assert_close(penalty([points], [du], [second]), 2 * area)


def test_cpgeo_quadrature_retains_control_gradients():
    surface = CPGEOSurface.initialize_cylinder(r0=2, length=8, seed_size=1)
    surface.pre_load()
    penalty = Fairness(max_curvature=.1)
    points, du, second = surface.get_r(), surface.get_rdu(), surface.get_rdu2()
    penalty.initialize(
        [points], [du], [second], [surface.get_points_weight()], surfaces=[surface],
    )
    origin = surface.control_points.detach().clone()

    def evaluate(scale):
        surface.set_surface_parameters(origin * scale)
        return penalty([points], [du], [second])

    scale = torch.tensor(1., requires_grad=True)
    gradient = torch.autograd.grad(evaluate(scale), scale)[0]
    difference = (evaluate(scale.detach() + 1e-5) - evaluate(scale.detach() - 1e-5)) / 2e-5
    torch.testing.assert_close(gradient, difference, rtol=1e-5, atol=1e-5)
    assert gradient.abs() > 0
