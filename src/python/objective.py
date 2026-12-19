"""Evaluate a trusted .morph objective in a separate process."""

import ast
import json
import sys
from pathlib import Path


def compile_variables(request):
    """Validate callback definitions without executing user code.

    Args:
        request (dict): Named functions and source strings.

    Returns:
        dict: One compiled code object per custom variable.
    """
    codes = {}
    for name, spec in request["python"].items():
        tree = ast.parse(spec["source"], filename=name + ".py")
        if not any(
            isinstance(node, ast.FunctionDef) and node.name == spec["function"]
            for node in tree.body
        ):
            raise ValueError("Missing Python function: " + spec["function"])
        codes[name] = compile(tree, name + ".py", "exec")
    return codes


def evaluate(request, codes, directory):
    """Differentiate a mixed objective on the archived equilibrium.

    Args:
        request (dict): Model, selected states, variables and signed terms.
        codes (dict): Compiled custom functions.
        directory (Path): Private exchange directory for this call.

    Returns:
        None. Writes named values and a contiguous float64 nodal gradient.
    """
    import numpy as np
    import torch
    import torchfea

    torch.set_default_dtype(torch.float64)
    functions = {}
    for name, code in codes.items():
        scope = {"__name__": name}
        exec(code, scope)  # noqa: S102 - explicitly trusted task callback, executed only by the child
        functions[name] = scope[request["python"][name]["function"]]

    model = torchfea.FEAController.load_model(request["model"], devices=["cpu"])
    results = [torchfea.StaticResult.load(path) for path in request["results"]]
    analyzer = torchfea.StaticSensitivityAnalyzer(model.definition, results)
    part = request["part"]
    design = model.definition.get_part(part).parameters.nodes
    values = {}

    def bind(definition, nodes):
        """Bind the current design to the sensitivity model.

        Args:
            definition (torchfea.AssemblyDefinition): Temporary assembly.
            nodes (torch.Tensor): Differentiable part coordinates.

        Returns:
            None. Updates the selected part in place.
        """
        definition.get_part(part).parameters = torchfea.PartParameters(nodes)

    def objective(states):
        """Combine signed responses on the same computation graph.

        Args:
            states (dict): Equilibrium states indexed by load case.

        Returns:
            torch.Tensor: Scalar objective before differentiation.
        """
        terms = {}
        for name, spec in request["python"].items():
            value = functions[name]({key: states[key] for key in spec["steps"]})
            if not (
                isinstance(value, torch.Tensor)
                and value.ndim == 0
                and value.requires_grad
                and value.isfinite().item()
            ):
                raise ValueError("Expected a finite differentiable scalar: " + name)
            terms[name] = value
        for name, (step, reference, component) in request["displacements"].items():
            state = states[step]
            assembly = state.apply()
            begin, _ = assembly.get_rgc_slice(reference)
            terms[name] = assembly.gc_to_rgc(state.gc)[begin + component]
        values.update({key: term.item() for key, term in terms.items()})
        return sum(sign * terms[name] for sign, name in request["terms"])

    if request["loads"]:
        gradient = analyzer.get_jacobian_sensitivity(
            request["steps"], request["loads"], design, bind, objective
        )
    else:
        gradient = analyzer.get_sensitivity(request["steps"], design, bind, objective)
    (directory / "values.json").write_text(json.dumps(values, allow_nan=False))
    np.savez(
        directory / "gradient.npz",
        gradient=gradient.detach().cpu().double().contiguous().numpy(),
    )


if __name__ == "__main__":
    folder = Path(sys.argv[1])
    task = json.loads((folder / "request.json").read_text())
    compiled = compile_variables(task)
    if "model" in task:
        evaluate(task, compiled, folder)
