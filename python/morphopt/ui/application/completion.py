"""Completions for script variables executed by the standalone Python worker."""

from __future__ import annotations

import re
from dataclasses import dataclass
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from ..model.problem import ProblemDefinition


@dataclass(frozen=True)
class CompletionItem:
    """One completion candidate shown in the editor popup."""

    label: str
    insert_text: str


_PYTHON_ITEMS = (
    CompletionItem("return", "return "),
    CompletionItem("if", "if "),
    CompletionItem("for", "for "),
    CompletionItem("import torch", "import torch"),
    CompletionItem("len()", "len()"),
    CompletionItem("range()", "range()"),
)

_OBJECTIVE_ITEMS = (
    CompletionItem("import torchfea", "import torchfea"),
    CompletionItem("states", "states"),
    CompletionItem("state.apply()", "state.apply()"),
    CompletionItem("state.gc", "state.gc"),
    CompletionItem("state.jacobian", "state.jacobian"),
    CompletionItem("assembly.gc_to_rgc(state.gc)", "assembly.gc_to_rgc(state.gc)"),
    CompletionItem("assembly.get_rgc_slice", "assembly.get_rgc_slice("),
    CompletionItem("design", "design"),
    CompletionItem(
        "torchfea.StaticSensitivityState", "torchfea.StaticSensitivityState"
    ),
    CompletionItem("torch.abs", "torch.abs("),
    CompletionItem("torch.cat", "torch.cat([])"),
    CompletionItem("torch.clamp", "torch.clamp("),
    CompletionItem("torch.flip", "torch.flip("),
    CompletionItem("torch.mean", "torch.mean("),
    CompletionItem("torch.norm", "torch.norm("),
    CompletionItem("torch.stack", "torch.stack([])"),
    CompletionItem("torch.sum", "torch.sum("),
    CompletionItem("torch.where", "torch.where("),
)

_TENSOR_MEMBERS = (
    "abs()",
    "backward()",
    "clone()",
    "cpu()",
    "detach()",
    "device",
    "dtype",
    "flatten()",
    "item()",
    "max()",
    "mean()",
    "min()",
    "norm()",
    "numpy()",
    "reshape()",
    "shape",
    "squeeze()",
    "sum()",
    "to()",
    "unsqueeze()",
    "view()",
)


def completion_items(
    slot_key: str,
    problem: ProblemDefinition | None = None,
    member_expression: str | None = None,
) -> list[CompletionItem]:
    """Return completions for the current script and available load cases.

    Args:
        slot_key (str): Current editor context.
        problem (ProblemDefinition | None): Editable problem definition shared by the UI
            application services.
        member_expression (str | None): Python member expression identifying the completion
            target.

    Returns:
        list[CompletionItem]: Completions appropriate for one hand-written code slot.
    """
    key = slot_key.lstrip("_")
    items = list(_PYTHON_ITEMS)
    if key in {"objective_function", "get_metrics"}:
        items.extend(_OBJECTIVE_ITEMS)
        items.extend(_objective_reference_items(problem))
        if _is_tensor_expression(member_expression):
            items.extend(_tensor_items(member_expression))
    return _unique_items(items)


def _is_tensor_expression(expression: str | None) -> bool:
    """Whether a member expression is a known state tensor.

    Args:
        expression (str | None): Expression before the member access dot.

    Returns:
        bool: True if a member expression is a known state tensor.
    """
    if not expression:
        return False
    return bool(re.search(r"\.(?:gc|jacobian\[[^\]]+\])(?:\[[^\]]+\])?$", expression))


def _tensor_items(expression: str) -> list[CompletionItem]:
    """Return Tensor members as full paths for the current GC expression.

    Args:
        expression (str): Python parameter expression evaluated in the definition's auxiliary
            namespace.

    Returns:
        list[CompletionItem]: Tensor members as full paths for the current GC expression.
    """
    return [
        CompletionItem(member, f"{expression}.{member}") for member in _TENSOR_MEMBERS
    ]


def _objective_reference_items(
    problem: ProblemDefinition | None,
) -> list[CompletionItem]:
    """Suggest objective expressions for the current load cases and reference points.

    Args:
        problem (ProblemDefinition | None): Active editor model, if one is open.

    Returns:
        list[CompletionItem]: Motion and derivative expressions, or an empty list without a model.
    """
    if problem is None:
        return []
    items: list[CompletionItem] = []
    for name in problem.reference_point_names():
        expression = f"assembly.get_rgc_slice({name!r})"
        items.append(CompletionItem(expression, expression))
    for load in problem.amplitude_components():
        expression = f"state.jacobian[{load.name!r}]"
        items.append(CompletionItem(expression, expression))
    for step in problem.steps.step_values if problem.steps else ():
        expression = f"states[{step!r}]"
        for suffix in ("", ".gc", ".apply()", ".jacobian"):
            items.append(CompletionItem(expression + suffix, expression + suffix))
    for group in ("geometry", "materials", "feamodel"):
        expression = f"design[{group!r}]"
        items.append(CompletionItem(expression, expression))
    return items


def _unique_items(items: list[CompletionItem]) -> list[CompletionItem]:
    """Preserve the first candidate for each displayed label.

    Args:
        items (list[CompletionItem]): Collection items supplied in their display or evaluation
            order.

    Returns:
        list[CompletionItem]: Preserve the first candidate for each displayed label.
    """
    seen: set[str] = set()
    unique: list[CompletionItem] = []
    for item in items:
        if item.label not in seen:
            seen.add(item.label)
            unique.append(item)
    return unique
