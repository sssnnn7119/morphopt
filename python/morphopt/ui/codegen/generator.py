"""Format the task shown in the read-only definition preview."""

import json

from ..model.problem import ProblemDefinition


def generate_source(problem: ProblemDefinition) -> str:
    """Serialize the native definition without running user scripts.

    Args:
        problem: Current editable definition.

    Returns:
        Formatted JSON for a .morph task.
    """
    return json.dumps(problem.to_dict(), ensure_ascii=False, indent=2) + "\n"
