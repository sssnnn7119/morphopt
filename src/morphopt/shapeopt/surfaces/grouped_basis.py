"""Grouped evaluation of fixed surface basis weights on live control points."""
from __future__ import annotations

from collections.abc import Callable
from functools import cache
from itertools import combinations

import numpy as np
import torch


def _reduce(points: torch.Tensor, columns: torch.Tensor, weights: torch.Tensor) -> torch.Tensor:
    """Reduce the selected basis fields for one rectangular group.

    Args:
        points (torch.Tensor): Control coordinates with shape (controls, 3).
        columns (torch.Tensor): Control indices with shape (width, samples).
        weights (torch.Tensor): Fixed coefficients with shape (fields, width, samples).

    Returns:
        torch.Tensor: Cartesian fields with shape (fields, samples, 3).
    """
    weights = weights.to(points)
    gathered = points[columns]
    return torch.stack([(gathered * w[:, :, None]).sum(0) for w in weights.unbind(0)])


def _transpose(
    points: torch.Tensor, columns: torch.Tensor, weights: torch.Tensor, gradient: torch.Tensor,
) -> torch.Tensor:
    """Apply the transpose of a group's linear map using PyTorch's vector-Jacobian product.

    Args:
        points (torch.Tensor): Primal with the control shape. Linearity permits a zero primal.
        columns (torch.Tensor): Padded control indices.
        weights (torch.Tensor): Frozen derivative coefficients.
        gradient (torch.Tensor): Cotangents with shape (fields, samples, 3).

    Returns:
        torch.Tensor: This group's contributions to the control gradients.
    """
    _, pullback = torch.func.vjp(lambda x: _reduce(x, columns, weights), points)
    return pullback(gradient)[0]


@cache
def _compiled(kernel: Callable) -> Callable:
    """Share one lazily compiled function across groups and rebuilt surfaces.

    Args:
        kernel (Callable): The reduction or its transpose.

    Returns:
        Callable: A dynamic kernel shared by all CUDA sampling grids.
    """
    return torch.compile(kernel, fullgraph=True, dynamic=True)


def _groups(counts: torch.Tensor) -> list[tuple[int, int]]:
    """Minimize padding over at most three contiguous ranges of neighbor counts.

    Args:
        counts (torch.Tensor): Number of basis entries per sample.

    Returns:
        list[tuple[int, int]]: Padded width and number of samples for each group.
    """
    unique, sizes = np.unique(counts.cpu().numpy(), return_counts=True)
    widths = unique.tolist()
    if len(widths) <= 3:
        return list(zip(widths, sizes.tolist()))
    # For each pair of cuts, the widest row in each range sets the storage cost.
    ends = sizes.cumsum().tolist()
    i, j = min(
        combinations(range(len(widths) - 1), 2),
        key=lambda cuts: (
            widths[cuts[0]] * ends[cuts[0]]
            + widths[cuts[1]] * (ends[cuts[1]] - ends[cuts[0]])
            + widths[-1] * (ends[-1] - ends[cuts[1]])
        ),
    )
    return [(widths[i], ends[i]), (widths[j], ends[j] - ends[i]), (widths[-1], ends[-1] - ends[j])]


class GroupedBasis:
    """Pack all fields on one sampling grid using the same control indices."""

    def __init__(
        self, indices: torch.Tensor, num_points: int, weights: tuple[torch.Tensor, ...],
    ) -> None:
        """Group samples by stencil width and preserve their original ordering.

        Args:
            indices (torch.Tensor): Query and control indices of the sparse entries.
            num_points (int): Number of samples, including any empty rows.
            weights (tuple[torch.Tensor, ...]): One coefficient vector per field.

        Returns:
            None: The packed grid is ready to evaluate live control coordinates.
        """
        self.num_points = num_points
        rows, columns = indices
        counts = torch.bincount(rows, minlength=num_points)
        groups = _groups(counts) or [(0, 0)]
        self.order = counts.argsort()
        self.inverse = self.order.argsort()
        self.sizes = [size for _, size in groups]
        self.blocks: list[tuple[torch.Tensor, torch.Tensor]] = []
        offsets = counts.cumsum(0) - counts
        # Native grids are row-major. External samples may have a different entry order.
        permutation = None if torch.all(rows[1:] >= rows[:-1]) else rows.argsort(stable=True)
        for (width, _), samples in zip(groups, self.order.split(self.sizes), strict=True):
            k = torch.arange(width, device=rows.device)[:, None]
            padding = k >= counts[samples]
            # Spread padded gradient writes across the first columns of the rows.
            entries = (offsets[samples] + k.masked_fill(padding, 0)).clamp_max(columns.numel() - 1)
            if permutation is not None:
                entries = permutation[entries]
            packed = torch.stack([w[entries] for w in weights])
            packed.masked_fill_(padding, 0)
            self.blocks.append((columns[entries].int(), packed))

    def __call__(self, points: torch.Tensor, fields: slice = slice(None)) -> torch.Tensor:
        """Evaluate selected fields and restore the original sample order.

        Args:
            points (torch.Tensor): Live Cartesian coordinates of all control points.
            fields (slice): Contiguous range of coefficient rows to evaluate together.

        Returns:
            torch.Tensor: Cartesian fields with shape (fields, samples, 3).
        """
        return _Mapping.apply(points, self, fields, len(points), False)


class _Mapping(torch.autograd.Function):
    """Keep the compiled calls inside a transform boundary for eager torch.func callers."""

    @staticmethod
    def forward(
        x: torch.Tensor, basis: GroupedBasis, fields: slice, num_controls: int, transpose: bool,
    ) -> torch.Tensor:
        """Apply the grouped map or its transpose.

        Args:
            x (torch.Tensor): Control coordinates or sample cotangents.
            basis (GroupedBasis): Fixed packed grid.
            fields (slice): Range of position or derivative coefficients.
            num_controls (int): Number of controls, including unused ones.
            transpose (bool): Whether to propagate gradients back to the controls.

        Returns:
            torch.Tensor: Derivatives or control gradients in the original input order.
        """
        # Joint evaluations have five derivatives and optionally position. Avoid
        # compiling separate variants for individual orders used during setup.
        blocks = [(cols, weights[fields]) for cols, weights in basis.blocks]
        compile_joint = x.is_cuda and blocks[0][1].shape[0] >= 5
        if not transpose:
            reduce = _compiled(_reduce) if compile_joint else _reduce
            values = [reduce(x, cols, weights) for cols, weights in blocks]
            return torch.cat(values, dim=1).index_select(1, basis.inverse)

        adjoint = _compiled(_transpose) if compile_joint else _transpose
        gradients = x.index_select(1, basis.order).split(basis.sizes, dim=1)
        zeros = x.new_zeros((num_controls, 3))
        return sum(
            adjoint(zeros, cols, weights, grad.contiguous())
            for (cols, weights), grad in zip(blocks, gradients, strict=True)
        )

    @staticmethod
    def setup_context(ctx, inputs, output) -> None:
        """Save only the fixed operator, independent of the current iterate.

        Args:
            ctx: PyTorch differentiation context.
            inputs: Input tensor, grid, selected fields, control count and direction.
            output: Result of the linear operation.

        Returns:
            None: The context retains no live control coordinates.
        """
        _, ctx.basis, ctx.fields, ctx.num_controls, ctx.transpose = inputs

    @staticmethod
    def backward(ctx, gradient: torch.Tensor) -> tuple[torch.Tensor, None, None, None, None]:
        """Reverse the linear map, including when differentiating its transpose.

        Args:
            ctx: PyTorch differentiation context.
            gradient (torch.Tensor): Cotangent of the output.

        Returns:
            tuple: Input gradient and no gradients for the fixed mapping and direction.
        """
        result = _Mapping.apply(gradient, ctx.basis, ctx.fields, ctx.num_controls, not ctx.transpose)
        return result, None, None, None, None

    @staticmethod
    def jvp(ctx, tangent: torch.Tensor, *metadata) -> torch.Tensor:
        """Apply the same linear operator to a control or cotangent perturbation.

        Args:
            ctx: PyTorch differentiation context.
            tangent (torch.Tensor): Perturbation of the differentiable input.
            *metadata: Unused tangents for the mapping parameters.

        Returns:
            torch.Tensor: Directional derivative of the output.
        """
        return _Mapping.apply(tangent, ctx.basis, ctx.fields, ctx.num_controls, ctx.transpose)

    @staticmethod
    def vmap(info, in_dims, x, *metadata):
        """Batch the independent cotangents produced by jacrev.

        Args:
            info: PyTorch batching metadata.
            in_dims: Batch dimensions of the input arguments.
            x: Batched control coordinates or sample gradients.
            *metadata: Shared grid, fields, control count and direction.

        Returns:
            tuple: Stacked results and their leading batch dimension.
        """
        values = [_Mapping.apply(v, *metadata) for v in x.movedim(in_dims[0], 0)]
        return torch.stack(values), 0
