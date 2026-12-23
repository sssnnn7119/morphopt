"""Exercise task validation through the actual CLI without executing task code."""

import json
import subprocess
import sys
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory


def check(task: dict, expected: str = "") -> None:
    """Verify the CLI result and diagnostic for one task.

    Args:
        task (dict): Modified copy of the bending task.
        expected (str): Expected error fragment, empty for a valid task.

    Returns:
        None. Raises if the checker reports a different result.
    """
    with TemporaryDirectory() as folder:
        path = Path(folder) / "input.morph"
        path.write_text(json.dumps(task), encoding="utf-8")
        result = subprocess.run(
            [sys.argv[1], "check", str(path)],
            capture_output=True,
            encoding="utf-8",
            check=False,
        )
        if result.returncode != int(bool(expected)) or expected not in result.stderr:
            raise AssertionError(
                (expected, result.returncode, result.stdout, result.stderr)
            )


if __name__ == "__main__":
    example = Path(sys.argv[2])
    task = json.loads(example.read_text(encoding="utf-8"))
    nodes = {node["kind"]: node for node in task["root"]["children"]}
    objective = nodes["objective"]["params"]["objective_function"]
    variable = objective["variables"]["objective"]
    script = example.parent / variable["file"]
    check(task, "Missing Python file")
    variable["file"] = str(script.resolve())
    check(task)
    settings = nodes["objective"]["params"]
    response = dict(type="displacement", step_name="load_case_1", reference_point_name="RP_1", component="ry")
    settings["metrics_terms"] = [dict(response, name="angle")]
    check(task)
    settings["objective_terms"] = [dict(response, direction="minimize", weight=2.0)]
    objective["expression"] = "+objective - term_0"
    check(task)
    objective["variables"]["term_0"] = dict(
        type="displacement", step="load_case_1", reference_point="RP_1", component="ry"
    )
    check(task, "Duplicate objective variable: term_0")
    del objective["variables"]["term_0"]
    settings["metrics_terms"][0]["name"] = "objective_1"
    check(task, "Duplicate metric: objective_1")
    del settings["metrics_terms"], settings["objective_terms"]
    objective["expression"] = "objective"
    variable["source"] = script.read_text(encoding="utf-8")
    check(task, "exactly one of file or source")
    del variable["file"]
    source = variable.pop("source")
    check(task, "exactly one of file or source")
    variable["source"] = 'raise RuntimeError("must not execute")\n' + source
    check(task)
    variable["source"] = "def objective(states)"
    check(task, "SyntaxError")
    variable["source"] = "def another(states): return 0"
    check(task, "Missing Python function")
    variable["source"] = "def objective(states): return states"
    variable["loads"] = ["pressure_1"]
    check(task, "[load, index]")
    variable["loads"] = [["pressure_1", 1]]
    check(task, "Invalid load parameter")
    variable["loads"] = [["pressure_1", 0], ["pressure_1", 0]]
    check(task, "Repeated load parameter")
    variable["loads"] = [["pressure_1", 0]]
    check(task)
    variable["steps"] = ["typo"]
    check(task, "Unknown objective step")
    objective["variables"]["objective"] = {
        "type": "displacement",
        "step": "load_case_1",
        "reference_point": "RP_1",
        "component": "ry",
    }
    check(task)
    objective["expression"] = "objective - missing"
    check(task, "Unknown objective variable")
    objective["expression"] = "sqrt(abs(objective * missing))"
    check(task, "Unknown objective variable")
    objective["expression"] = "1.25e-2"
    check(task, "Unused objective variable")
    for expression in (
        "unknown(objective)",
        "objective + sin()",
        "log(objective, 2)",
        "sqrt(1 + objective",
        "objective ^",
        "2objective",
        "objective % 2",
        "objective + 1.2e-",
        "objective + 1.2.3",
    ):
        objective["expression"] = expression
        check(task, "objective")
    objective["expression"] = "objective"
    solver = nodes["solver"]["params"]
    solver["task_step_list"] = [["load_case_1"], ["load_case_1"]]
    check(task, "repeated solver step")
    solver["task_step_list"] = []

    parts = nodes["geometry"]["children"]
    children = parts[0]["children"]
    updates = nodes["updater"]["params"]["geometry"][0]
    original = updates["symmetry_constraints"]
    # Both surface families can coexist. Each rule must address a surface of its own type.
    inner = children[2]["params"]
    inner["type"] = "bsp_cylinder"
    check(task, "Expected a CPGEO surface")
    rotation = {"type": "BspRotation", "surface_index": 1, "params": {"order": 5}}
    updates["symmetry_constraints"] = [original[0], rotation]
    check(task)
    rotation["surface_index"] = 0
    check(task, "Expected a B-spline surface")
    rotation["surface_index"] = -1
    check(task, "Invalid surface_index")
    inner["type"] = "cpgeo_cylinder"
    updates["symmetry_constraints"] = original

    loads = {node["name"]: node["params"] for node in nodes["loads"]["children"]}
    pressure = loads["pressure_1"]
    second = deepcopy(children[0])
    second["name"] = "actuator-2"
    second["params"]["translation"] = [1, 2, 3]
    second["params"]["rotation"] = [0, 0.5, 0]
    children.insert(2, second)
    pressure["instance_name"] = second["name"]
    check(task)
    second["params"]["rotation"] = [0, 1]
    check(task, "three entries in rotation")
    second["params"]["rotation"] = [0, 0.5, 0]
    second["name"] = "actuator-1"
    check(task, "Duplicate instance")
    children.pop(2)
    check(task, "Unknown instance")
    pressure["instance_name"] = "actuator-1"

    another = deepcopy(parts[0])
    another["name"] = "another"
    parts.append(another)
    check(task, "Duplicate instance")
    parts.pop()

    children.pop(0)
    for load in loads.values():
        if "instance_name" in load:
            load["instance_name"] = "actuator"
    check(task)
    components = nodes["loads"]["children"]
    components.reverse()
    check(task)
    loads["couple_1"]["rp_name"] = "pressure_1"
    check(task, "Unknown reference point")
    loads["couple_1"]["rp_name"] = "RP_1"
    step = nodes["steps"]["params"]["step_values"]["load_case_1"]
    del step["pressure_1"]
    check(task)
    step["unknown"] = [1.0]
    check(task, "Unknown load")
    del step["unknown"]
    step["pressure_1"] = [0.06, 0.01]
    check(task, "Invalid parameter count")
    step["pressure_1"] = [0.06]
    material = nodes["materials"]["children"][0]["params"]
    material["part_name"] = "missing"
    check(task, "Invalid material assignment")
    material["part_name"] = "actuator"
    update = nodes["updater"]["params"]["geometry"][0]
    objectives = update["objective_functions"]
    update["objective_functions"] = []
    check(task, "Missing updater objective")
    update["objective_functions"] = objectives
    children[0]["params"]["type"] = "brep"
    check(task, "Unsupported surface")
