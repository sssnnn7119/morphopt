"""Regression tests for shared control-point reads during surface evaluation."""

import pytest
import torch

from morphopt.shapeopt.surfaces.base_surface import ControlPointSurface


@pytest.mark.parametrize("flip", [False, True])
def test_shared_geometry_and_derivatives(flip):
    """Check oriented values and control gradients against independent dense products.

    Args:
        flip (bool): Whether the surface bounds a cavity.

    Returns:
        None: Assertions cover both the sampling mesh and a separate quadrature rule.
    """
    surface = ControlPointSurface()
    surface._flip = flip
    indices = torch.tensor([[0, 0, 1, 1], [0, 1, 1, 2]])
    weights = torch.arange(24, dtype=torch.float32).reshape(6, 4) / 7
    faces = torch.empty((0, 3), dtype=torch.long)
    surface.apply_preload_data(surface.PreLoadData(
        torch.zeros(2, 2), *weights, indices, faces,
    ))
    # The external rule has different control indices and an empty final row.
    external = surface.PreLoadData(
        torch.zeros(3, 2), *weights, indices.flip(1), faces,
    )
    surface._cps = torch.arange(9, dtype=torch.float64).reshape(3, 3)
    for preload, grid in ((surface.preload_data, indices), (external, indices.flip(1))):
        controls = (surface.control_points.detach() + 1).requires_grad_()
        surface.control_points = controls
        if preload is external:
            actual = surface.get_derivatives(preload)
        else:
            actual = surface.get_geometry_values()

        basis = controls.new_zeros((6, preload.num_points, 3))
        basis[:, grid[0], grid[1]] = weights.to(controls)
        r, du, dv, duu, duv, dvv = basis @ controls
        if not flip:
            du, duv = -du, -duv
        first = torch.stack((du, dv), dim=-1)
        second = torch.stack((duu, duv, duv, dvv), dim=-1).unflatten(-1, (2, 2))
        expected = (first, second) if preload is external else (r, first, second)
        torch.testing.assert_close(actual, expected)
        torch.testing.assert_close(surface.get_r(preload), r)
        torch.testing.assert_close(surface.get_rdu(preload), first)
        torch.testing.assert_close(surface.get_rdu2(preload), second)
        gradient, = torch.autograd.grad(sum(t.square().sum() for t in actual), controls)
        reference, = torch.autograd.grad(sum(t.square().sum() for t in expected), controls)
        torch.testing.assert_close(gradient, reference)


def test_preload_reuses_groups_but_refreshes_controls():
    """Check reuse across independent optimization steps and grid replacement.

    Returns:
        None: Each evaluation uses the current control tensor and its own gradient graph.
    """
    surface = ControlPointSurface()
    indices = torch.tensor([[0, 1, 1], [0, 0, 1]])
    preload = surface.PreLoadData(
        torch.zeros(2, 2), *torch.ones(6, 3), indices, torch.empty((0, 3), dtype=torch.long),
    )
    surface.apply_preload_data(preload)
    surface._cps = torch.zeros(2, 3)
    blocks = preload.blocks
    for scale in (1., 3.):
        controls = torch.full((2, 3), scale, requires_grad=True)
        surface.set_surface_parameters(controls)
        positions, _, _ = surface.get_geometry_values()
        expected = torch.stack((controls[0], controls.sum(dim=0)))
        torch.testing.assert_close(positions, expected)
        gradient, = torch.autograd.grad(positions.sum(), controls)
        torch.testing.assert_close(gradient, controls.new_tensor([[2., 2., 2.], [1., 1., 1.]]))
        assert preload.blocks is blocks

    rebuilt = surface.PreLoadData(
        preload.uv, *torch.ones(6, 3), 1 - indices, preload.faces,
    )
    surface.apply_preload_data(rebuilt)
    torch.testing.assert_close(surface.get_r(), expected.flip(0))
