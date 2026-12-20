"""Scalar expression and preview helpers for native task definitions."""

from __future__ import annotations

import ast
import re

from ..model.problem import ProblemDefinition


class DefinitionValues:
    """Resolve literal preview values without executing task scripts."""

    def __init__(self, problem: ProblemDefinition | None):
        """Bind a preview to the current editable definition.

        Args:
            problem: The active model, if available.
        """
        self.problem = problem

    def resolve(self, value):
        """Resolve a scalar or nested sequence supplied by an editor.

        Args:
            value: A numeric literal or a sequence of literals.

        Returns:
            The corresponding native value with sequence entries resolved.
        """
        if isinstance(value, str):
            return ast.literal_eval(value)
        if isinstance(value, (list, tuple)):
            return [self.resolve(item) for item in value]
        return value


_NAME = r"[a-zA-Z_][a-zA-Z_0-9]*"


def expression_names(expression: str) -> set[str]:
    """Read the names in the signed scalar sum accepted by the kernel.

    Args:
        expression: A native objective expression.

    Returns:
        The referenced variable names, or an empty set for an invalid sum.
    """
    if not re.fullmatch(rf"\s*-?\s*{_NAME}(?:\s*[+-]\s*{_NAME})*\s*", expression):
        return set()
    return set(re.findall(_NAME, expression))


def remove_variables(definition: dict, names: set[str]) -> None:
    """Remove selected variables and their signed terms from a complete sum.

    Args:
        definition: Mutable objective function from the task.
        names: Names selected for removal.

    Returns:
        None. An unfinished expression stays available for manual editing.
    """
    for name in names:
        definition["variables"].pop(name, None)
    expression = definition["expression"]
    if expression_names(expression) & names:
        terms = re.findall(rf"([+-]?)\s*({_NAME})", expression)
        definition["expression"] = "".join(
            f" {sign or '+'} {name}" for sign, name in terms if name not in names
        ).lstrip("+ ")
