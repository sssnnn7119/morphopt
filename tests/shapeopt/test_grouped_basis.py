"""Grouped CPGEO quadrature must preserve sample order and control derivatives."""

import pytest
import torch

from morphopt.shapeopt.surfaces.base_surface import ControlPointSurface
from morphopt.shapeopt.surfaces.grouped_basis import _groups


def test_group_widths_minimize_padding():
    """Check a distribution with an isolated high-degree row and repeated low degrees.

    Returns:
        None: The three widths minimize total stored entries for this distribution.
    """
    counts = torch.tensor([21, 19, 20, 36, 19, 20, 19, 19])
    assert _groups(counts) == [(19, 4), (21, 3), (36, 1)]
    assert _groups(torch.tensor([8, 8])) == [(8, 2)]
    assert _groups(torch.tensor([7, 3, 7])) == [(3, 1), (7, 2)]


@pytest.mark.parametrize("device", [
    "cpu",
    pytest.param("cuda", marks=pytest.mark.skipif(not torch.cuda.is_available(), reason="CUDA unavailable")),
])
def test_grouped_derivatives_match_sparse_across_updates(device):
    """Compare shuffled quadrature samples and independent control graphs.

    Args:
        device (str): Device for the grouped and sparse reference maps.

    Returns:
        None: Both orientations, gradients and batched Jacobian rows match.
    """
    surface = ControlPointSurface()
    counts = torch.tensor([5, 2, 4, 8, 3, 2, 8, 4, 5, 2], device=device)
    rows = torch.repeat_interleave(torch.arange(len(counts), device=device), counts)
    columns = torch.arange(len(rows), device=device) % 8
    weights = torch.arange(6 * len(rows), dtype=torch.float64, device=device).view(6, -1) / len(rows)
    preload = surface.PreLoadData(
        weights.new_zeros(len(counts), 2), *weights, torch.stack((rows, columns)),
        rows.new_empty((0, 3)),
    )
    assert len(preload.blocks) == 3
    assert sum(cols.numel() for cols, _ in preload.blocks) < len(counts) * 8
    dense = weights.new_zeros((6, len(counts), 9))
    dense[:, rows, columns] = weights
    origin = torch.arange(27, dtype=weights.dtype, device=device).view(9, 3) / 10
    surface._cps = origin

    def objective(x, reference):
        """Evaluate all fields and both derivative orders against dense matrix products.

        Args:
            x (torch.Tensor): Live control coordinates.
            reference (bool): Use the independent dense reference.

        Returns:
            torch.Tensor: Two scalar objectives for batched reverse-mode differentiation.
        """
        if reference:
            r, du, dv, duu, duv, dvv = dense @ x
            return torch.stack((r.square().sum() + du.square().sum() + dv.square().sum(),
                                duu.square().sum() + 2 * duv.square().sum() + dvv.square().sum()))
        surface.set_surface_parameters(x)
        r, first, second = surface.get_geometry_values()
        return torch.stack((r.square().sum() + first.square().sum(), second.square().sum()))

    surface.apply_preload_data(preload)
    jacobian = torch.func.jacrev(objective)
    gradient = torch.func.grad_and_value(lambda x, reference: objective(x, reference).sum())
    for flip in (True, False):
        surface._flip = flip
        controls = origin + int(flip)
        surface.set_surface_parameters(controls)
        torch.testing.assert_close(preload(controls), dense @ controls)
        torch.testing.assert_close(surface.get_derivatives(), surface.get_geometry_values()[1:])
        torch.testing.assert_close(jacobian(controls, False), jacobian(controls, True))
        torch.testing.assert_close(gradient(controls, False), gradient(controls, True))
    tangent = torch.ones_like(origin)
    _, direction = torch.func.jvp(preload, (origin,), (tangent,))
    torch.testing.assert_close(direction, dense @ tangent)
    if device == "cpu":
        assert torch.autograd.gradgradcheck(preload, (origin.requires_grad_(),), fast_mode=True)
