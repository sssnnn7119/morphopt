"""Named load cases, reference tracking and workspace-owned case generation."""

from __future__ import annotations

import ast
import hashlib
import io
import json
import math
import tokenize
from uuid import uuid4

from ...utils.paths import sanitize_name
from ...utils.quadrature import actuation_boundary_gauss_points
from ..i18n import localized_message, tr
from ..model.problem import ProblemDefinition
from .expressions import remove_variables

WORKSPACE_AXES = {
    "workspace_plane": [0, 2],
    "workspace_space": [0, 1, 2],
    "workspace_rotation": [3, 4, 5],
    "workspace_pose": [0, 2, 4],
}


def term_case_names(term: dict) -> set[str]:
    """Return term case names.

    Args:
        term (dict): Physical objective or metric configuration being edited.

    Returns:
        set[str]: Term case names.
    """
    names = set(term.get("case_names", []))
    if term.get("step_name"):
        names.add(term["step_name"])
    if term.get("step"):
        names.add(term["step"])
    names.update(term.get("steps", []))
    return names


def objective_terms(problem: ProblemDefinition) -> list[dict]:
    """Return objective terms.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.

    Returns:
        list[dict]: Objective terms.
    """
    if problem.objective is None:
        return []
    if problem.objective.objective_function is not None:
        return list(problem.objective.objective_function["variables"].values())
    return [*problem.objective.objective_terms, *problem.objective.metrics_terms]


def referenced_steps(
    problem: ProblemDefinition, exclude: tuple[dict, ...] = ()
) -> set[str]:
    """Return referenced steps.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        exclude (tuple[dict, ...]): Entries omitted from the resulting selection.

    Returns:
        set[str]: Referenced steps.
    """
    names = set()
    for term in objective_terms(problem):
        if not any(term is omitted for omitted in exclude):
            names.update(term_case_names(term))
    if problem.solver:
        names.update(name for group in problem.solver.task_step_list for name in group)
    return names


def case_objectives(problem: ProblemDefinition, name: str) -> list[dict]:
    """Return objective and metric terms that reference the named case.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        name (str): Name identifying the item in its owning collection.

    Returns:
        list[dict]: Objective and metric terms that reference the named case.
    """
    return [term for term in objective_terms(problem) if name in term_case_names(term)]


def unused_cases(problem: ProblemDefinition, terms: list[dict]) -> list[str]:
    """List cases made unreferenced by removing these terms, in registration order.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        terms (list[dict]): Objective or metric term configurations in evaluation order.

    Returns:
        list[str]: List cases made unreferenced by removing these terms, in registration order.
    """
    candidates = set().union(*(term_case_names(term) for term in terms))
    owners = {term["id"] for term in terms if "id" in term}
    candidates.update(
        name for name, owner in problem.steps.generated_by.items() if owner in owners
    )
    retained = referenced_steps(problem, exclude=tuple(terms))
    return [
        name
        for name in problem.steps.step_values
        if name in candidates and name not in retained
    ]


def remove_objectives(
    problem: ProblemDefinition, terms: list[dict], remove_unused: bool
) -> None:
    """Remove selected terms and apply the user's case-retention choice.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        terms (list[dict]): Objective or metric term configurations in evaluation order.
        remove_unused (bool): Remove generated load cases that have no remaining references when
            True.
    """
    removable = unused_cases(problem, terms) if remove_unused else []
    definition = problem.objective.objective_function
    if definition is not None:
        remove_variables(
            definition,
            {
                name
                for name, variable in definition["variables"].items()
                if any(variable is term for term in terms)
            },
        )
    for collection in (
        problem.objective.objective_terms,
        problem.objective.metrics_terms,
    ):
        collection[:] = [
            term for term in collection if not any(term is removed for removed in terms)
        ]
    owners = {term["id"] for term in terms if "id" in term}
    for name, owner in list(problem.steps.generated_by.items()):
        if owner in owners:
            del problem.steps.generated_by[name]
    for name in removable:
        del problem.steps.step_values[name]
        problem.steps.generated_by.pop(name, None)


def _rename_script_case(problem: ProblemDefinition, old: str, new: str) -> None:
    for variable in objective_terms(problem):
        text = variable.get("source")
        if not text or old not in variable.get("steps", []):
            continue
        try:
            tokens = list(tokenize.generate_tokens(io.StringIO(text).readline))
            for index, token in enumerate(tokens):
                if (
                    token.type == tokenize.STRING
                    and ast.literal_eval(token.string) == old
                ):
                    tokens[index] = token._replace(string=repr(new))
            updated = tokenize.untokenize(tokens)
        except (SyntaxError, ValueError, tokenize.TokenError):
            continue
        variable["source"] = updated


def remove_case(
    problem: ProblemDefinition, name: str, remove_terms: bool, remove_unused: bool
) -> None:
    """Delete a case, removing its referring terms or clearing their references.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        name (str): Name identifying the item in its owning collection.
        remove_terms (bool): Remove dependent objective or penalty terms when True.
        remove_unused (bool): Remove generated load cases that have no remaining references when
            True.
    """
    terms = case_objectives(problem, name)
    if remove_terms and terms:
        remove_objectives(problem, terms, remove_unused)
    else:
        for term in terms:
            if "step" in term:
                term["step"] = ""
            if "steps" in term:
                term["steps"] = [step for step in term["steps"] if step != name]
            if "step_name" in term:
                term["step_name"] = None
            if "case_names" in term:
                term["case_names"] = []
    if problem.solver:
        problem.solver.task_step_list = [
            remaining
            for group in problem.solver.task_step_list
            if (remaining := [case for case in group if case != name])
        ]
    problem.steps.step_values.pop(name, None)
    problem.steps.generated_by.pop(name, None)


def rename_case(problem: ProblemDefinition, old: str, new: str) -> None:
    """Return rename case.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        old (str): Previous value or snapshot before the edit.
        new (str): New value or snapshot after the edit.
    """
    new = new.strip()
    if (
        not new
        or new != sanitize_name(new)
        or any(
            name != old and name.casefold() == new.casefold()
            for name in problem.steps.step_values
        )
    ):
        raise ValueError(localized_message("ui.load_cases.invalid_name"))
    if new == old:
        return
    problem.steps.step_values = {
        new if name == old else name: values
        for name, values in problem.steps.step_values.items()
    }
    if old in problem.steps.generated_by:
        problem.steps.generated_by[new] = problem.steps.generated_by.pop(old)
    _rename_script_case(problem, old, new)
    for term in objective_terms(problem):
        for field in ("step", "step_name"):
            if term.get(field) == old:
                term[field] = new
        for field in ("steps", "case_names"):
            if field in term:
                term[field] = [new if name == old else name for name in term[field]]
    if problem.solver:
        problem.solver.task_step_list = [
            [new if name == old else name for name in group]
            for group in problem.solver.task_step_list
        ]


def workspace_spec(term: dict, problem: ProblemDefinition) -> dict:
    """Return workspace spec.

    Args:
        term (dict): Physical objective or metric configuration being edited.
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.

    Returns:
        dict: Workspace spec.
    """
    axes = WORKSPACE_AXES[term["kind"]]
    inputs = term.get("inputs", [])
    if len(inputs) != len(axes):
        raise ValueError(
            localized_message(
                "ui.workspace_objective.requires_inputs",
                count=len(axes),
                selected=len(inputs),
            )
        )
    if term.get("reference_point_name") not in problem.reference_point_names():
        raise ValueError(localized_message("ui.workspace_objective.requires_reference"))
    components = {load.name: load for load in problem.amplitude_components()}
    seen = set()
    for entry in inputs:
        upper = float(entry["upper"])
        if not math.isfinite(upper) or upper <= 0:
            raise ValueError(localized_message("ui.workspace_objective.invalid_upper"))
        if not entry["parameters"]:
            raise ValueError(
                localized_message("ui.workspace_objective.requires_parameter")
            )
        for name, component in entry["parameters"]:
            if (
                name not in components
                or not 0 <= component < components[name].num_values
                or (name, component) in seen
            ):
                raise ValueError(
                    localized_message("ui.workspace_objective.invalid_parameters")
                )
            seen.add((name, component))
    order = int(term.get("gauss_order", 2))
    points, weights, tangents, orientations = actuation_boundary_gauss_points(
        [(0.0, float(entry["upper"])) for entry in inputs], order
    )
    return {
        "axes": axes,
        "points": points,
        "weights": weights.tolist(),
        "tangents": tangents.tolist(),
        "orientations": orientations.tolist(),
    }


def workspace_case_status(term: dict, problem: ProblemDefinition) -> str:
    """Describe registered Gauss-point cases or the missing workspace settings.

    Args:
        term (dict): Physical objective or metric configuration being edited.
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.

    Returns:
        str: Describe registered Gauss-point cases or the missing workspace settings.
    """
    try:
        spec = workspace_spec(term, problem)
    except (ValueError, TypeError, KeyError) as error:
        return str(error)
    names = term.get("case_names", [])
    registered = len(names) == len(spec["points"]) and all(
        name in problem.steps.step_values for name in names
    )
    if registered:
        key = "ui.workspace_objective.cases_generated"
    elif not names and "case_signature" in term:
        key = "ui.workspace_objective.cases_cleared"
    else:
        key = "ui.workspace_objective.case_count"
    return tr(key, count=len(spec["points"]))


def synchronize_workspaces(problem: ProblemDefinition) -> None:
    """Return synchronize workspaces.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
    """
    if problem.steps is None or problem.objective is None:
        return
    steps = problem.steps
    terms = [
        term for term in objective_terms(problem) if term.get("type") == "workspace"
    ]
    active = set()
    for term in terms:
        owner = term.setdefault("id", uuid4().hex)
        active.add(owner)
        try:
            spec = workspace_spec(term, problem)
        except (ValueError, KeyError, TypeError):
            continue
        signature = hashlib.sha256(
            json.dumps([term["inputs"], term["gauss_order"]], sort_keys=True).encode()
        ).hexdigest()
        names = term.get("case_names", [])
        # Keep deliberately cleared references empty until the sampling changes.
        complete = len(names) == len(spec["points"]) and all(
            name in steps.step_values for name in names
        )
        if complete and "case_signature" not in term:
            # A hand-authored native task already specifies its own quadrature cases.
            term["case_signature"] = signature
        if term.get("case_signature") == signature and (not names or complete):
            continue
        retained = referenced_steps(problem, exclude=(term,))
        for name, case_owner in list(steps.generated_by.items()):
            if case_owner == owner:
                if name not in retained:
                    steps.step_values.pop(name, None)
                steps.generated_by.pop(name, None)
        names = []
        prefix = term.setdefault("name", f"workspace_{len(active)}")
        for index, point in enumerate(spec["points"], 1):
            base = f"{prefix}_case_{index}"
            name, suffix = base, 2
            while name in steps.step_values:
                name = f"{base}_{suffix}"
                suffix += 1
            values = {
                load: load.default_values() for load in problem.amplitude_components()
            }
            loads = {load.name: load for load in values}
            for entry, amplitude in zip(term["inputs"], point):
                for load, component in entry["parameters"]:
                    values[loads[load]][component] = float(amplitude)
            steps.step_values[name] = values
            steps.generated_by[name] = owner
            names.append(name)
        term["case_names"], term["case_signature"] = names, signature
    for name, owner in list(steps.generated_by.items()):
        if owner not in active:
            del steps.generated_by[name]
