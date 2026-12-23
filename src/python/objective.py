"""Evaluate Python variables and their local derivatives for the C++ objective."""

import ast
import gc
import inspect
import json
import os
import sys
from functools import partial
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


def model_field(definition, path):
    """Locate a differentiable field in the current archived model.

    Args:
        definition (torchfea.AssemblyDefinition): Current definition.
        path (list): Field type, owning components and optional material depth.

    Returns:
        tuple: Parameter object and the name of its tensor attribute.
    """
    field, name, *target = path
    if field == "nodes":
        return definition.get_part(name).parameters, "nodes"
    if field == "reference_point":
        return definition.get_reference_point(name).parameters, "node"
    if field == "material":
        element, name_in_block, depth, key = target
        block = definition.get_part(name).get_element(element)
        material = block.get_material(name_in_block)
        for _ in range(depth):
            material = material.material
        return material.parameters, key
    if field == "energy":
        element, energy, key = target
        block = definition.get_part(name).get_element(element)
        return block.get_energy(energy).parameters, key
    raise ValueError(f"Unknown model field {field}")


def evaluate(request, codes, directory):
    """Return each Python scalar and its partials at the current equilibrium.

    Args:
        request (dict): Model path, field paths, selected columns and tensor keys.
        codes (dict): Compiled custom functions.
        directory (Path): Private directory shared with the calling process.

    The C++ caller owns the expression, design mapping and equilibrium adjoint.
    """
    import numpy as np
    import torch
    import torchfea

    torch.set_default_dtype(torch.float64)
    model = torchfea.FEAController.load_model(request["model"], devices=["cpu"])
    if model.definition.get_model_hash() != request["model_hash"]:
        raise ValueError("Python callback model differs from the solved model")

    # Use the same input indices as the caller. Model fields need no second copy on disk.
    inputs = {}
    for index, path in enumerate(request["fields"]):
        owner, key = model_field(model.definition, path)
        inputs[str(index)] = getattr(owner, key).requires_grad_()
    with np.load(directory / "inputs.npz") as data:
        for key, array in data.items():
            inputs[key] = torch.from_numpy(array).requires_grad_()

    design = {"geometry": {}, "feamodel": {}, "materials": {}}
    for name, key in request["blocks"].items():
        group, component = name.split("/", 1)
        design.setdefault(group, {})[component] = inputs[key]

    assembly = None

    def apply(step):
        """Prepare the shared assembly only when a callback requests it."""
        nonlocal assembly
        if assembly is None:
            assembly = model.initialize()
            assembly.prepare()
        assembly.apply(None, model.solver.get_step(step))
        return assembly

    def selected_state(step, loads):
        """Restore original column indices and hide loads outside this callback."""
        state = request["states"][step]
        blocks = {}
        for load, selected in loads.items():
            layout = state["jacobian"][load]
            compact = inputs[layout["key"]]
            if len(selected) == layout["width"]:
                blocks[load] = compact
                continue
            positions = [layout["indices"].index(i) for i in selected]
            block = compact.new_zeros((compact.shape[0], layout["width"]))
            block[:, selected] = compact[:, positions]
            blocks[load] = block
        return torchfea.StaticSensitivityState(
            partial(apply, step), inputs[state["gc"]], blocks
        )

    values = {}
    partials = {}
    for name, code in codes.items():
        spec = request["python"][name]
        scope = {"__name__": name}
        exec(code, scope)  # noqa: S102 - explicitly trusted task callback, executed only by the child
        fn = scope[spec["function"]]
        states = {step: selected_state(step, spec["loads"]) for step in spec["steps"]}
        value = (
            fn(states, design=design)
            if "design" in inspect.signature(fn).parameters
            else fn(states)
        )
        if not (
            isinstance(value, torch.Tensor)
            and value.ndim == 0
            and value.requires_grad
            and value.isfinite().item()
        ):
            raise ValueError("Expected a finite differentiable scalar: " + name)
        values[name] = {"value": value.item(), "partials": {}}
        if name.startswith("#"):
            continue  # Observations have no contribution to the objective gradient.
        derivatives = torch.autograd.grad(
            value, tuple(inputs.values()), allow_unused=True, retain_graph=True
        )
        for index, derivative in zip(inputs, derivatives):
            if derivative is not None:
                key = str(len(partials))
                values[name]["partials"][index] = key
                partials[key] = derivative.detach().cpu().double().contiguous().numpy()

    (directory / "values.json").write_text(json.dumps(values, allow_nan=False))
    np.savez(directory / "partials.npz", **partials)


def serve(folder, request_fd, reply_fd):
    """Handle one synchronous request at a time until the C++ owner requests shutdown.

    Args:
        folder (Path): Working directory shared with this worker only.
        request_fd (int): Private descriptor for requests. EOF signals shutdown.
        reply_fd (int): Private descriptor for acknowledgements.

    Returns:
        None. An uncaught callback error terminates the worker without acknowledging stale results.
    """
    if os.name == "nt":
        import msvcrt

        request_fd = msvcrt.open_osfhandle(request_fd, os.O_RDONLY | os.O_BINARY)
        reply_fd = msvcrt.open_osfhandle(reply_fd, os.O_WRONLY | os.O_BINARY)
    os.set_inheritable(request_fd, False)
    os.set_inheritable(reply_fd, False)
    while os.read(request_fd, 1) == b"R":
        task = json.loads((folder / "request.json").read_text(encoding="utf-8"))
        compiled = compile_variables(task)
        if "model" in task:
            evaluate(task, compiled, folder)
            # Release callback cycles and their autograd graphs before the next design.
            gc.collect()
        os.write(reply_fd, b"K")


if __name__ == "__main__":
    directory = Path(__file__).parent
    sys.stderr = (directory / "error.log").open("w", encoding="utf-8", buffering=1)
    serve(directory, int(sys.argv[1]), int(sys.argv[2]))
