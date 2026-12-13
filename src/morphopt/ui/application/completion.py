"""Context-aware, dependency-free completions for MorphOpt code slots.

The generated source is the authority for execution, but hand-written code
slots only edit a method body.  This module supplies the small, stable part of
that method context which is useful while typing: known ``self`` attributes,
current surface indices, and load/component names.  It intentionally does not
attempt full Python type inference; an optional language-server integration can
be added behind the same completion protocol later.
"""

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
    CompletionItem("self", "self"),
    CompletionItem("self.fe", "self.fe"),
    CompletionItem("self.fe_results", "self.fe_results"),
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

_SURFACE_CONSTRAINT_ITEMS = (
    CompletionItem("self", "self"),
    CompletionItem("self.surface_interfaces()", "self.surface_interfaces()"),
    CompletionItem("self.surface_interface(0)", "self.surface_interface(0)"),
    CompletionItem("torch.flip(..., dims=[1])", "torch.flip("),
    CompletionItem("pass", "pass"),
)


def completion_items(
    slot_key: str,
    problem: ProblemDefinition | None = None,
    member_expression: str | None = None,
) -> list[CompletionItem]:
    """Return completions appropriate for one hand-written code slot.

    ``slot_key`` intentionally accepts editor contexts (for example ``"_objective_function"``
    for custom objective code) and generated method names. Candidate labels remain
    deterministic; model-derived entries are appended in tree order.

    Args:
        slot_key (str): Class-binding slot identifying the framework declaration.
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
        items.extend(_objective_result_items(problem))
        items.extend(_objective_reference_items(problem))
        if _is_tensor_expression(member_expression):
            items.extend(_tensor_items(member_expression))
    elif key == "apply_surface_constraints":
        items.extend(_SURFACE_CONSTRAINT_ITEMS)
        items.extend(_surface_items(problem))
    return _unique_items(items)


def _is_tensor_expression(expression: str | None) -> bool:
    """Whether a member expression is a known ``FEAResult.gc`` tensor.

    Args:
        expression (str | None): Python parameter expression evaluated in the definition's
            auxiliary namespace.

    Returns:
        bool: True if a member expression is a known ``FEAResult.gc`` tensor.
    """
    if not expression:
        return False
    return bool(re.search(r"\.gc(?:\[[^\]]+\])?$", expression))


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
    names = [component.name for component in problem.amplitude_components()]
    references = [node.name for node in problem.fea_components() if node.type == "ReferencePoint"]
    for step_name in _result_names(problem):
        for reference in references:
            motion = f"self.motion({step_name!r}, {reference!r})"
            items.append(CompletionItem(motion, motion))
            for name in names:
                code = f"self.jacobian({step_name!r}, {reference!r}, {name!r})"
                items.append(CompletionItem(code, code))
    items.extend(CompletionItem(repr(name), repr(name)) for name in names)
    return items


def _objective_result_items(problem: ProblemDefinition | None) -> list[CompletionItem]:
    """Build result candidates from the current number of load steps.

    Args:
        problem (ProblemDefinition | None): Editable problem definition shared by the UI
            application services.

    Returns:
        list[CompletionItem]: Expressions for each named result and its generalized coordinates.
    """
    items: list[CompletionItem] = []
    for step_name in _result_names(problem):
        result = f"self.fe_results[{step_name!r}]"
        items.extend(
            (
                CompletionItem(result, result),
                CompletionItem(f"{result}.gc", f"{result}.gc"),
                CompletionItem(f"{result}.gc[-2]", f"{result}.gc[-2]"),
                CompletionItem(f"return {result}.gc[-2]", f"return {result}.gc[-2]"),
            )
        )
    return items


def _result_names(problem: ProblemDefinition | None) -> list[str]:
    """Registered result names available to objective code.

    Args:
        problem (ProblemDefinition | None): Editable problem definition shared by the UI
            application services.

    Returns:
        list[str]: Registered result names available to objective code.
    """
    return (
        list(problem.steps.step_values) if problem is not None and problem.steps else []
    )


def _surface_items(problem: ProblemDefinition | None) -> list[CompletionItem]:
    if problem is None:
        return []
    items: list[CompletionItem] = []
    for part in problem.boundary_part_nodes():
        for index, surface in enumerate(part.surfaces):
            expression = f"self.surface_interfaces()[{index}]"
            items.append(
                CompletionItem(
                    f"{expression} ({part.name}: {surface.surface_type})",
                    expression,
                )
            )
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
