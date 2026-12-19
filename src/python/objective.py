"""Evaluate a trusted .morph objective in a separate process."""

import ast
import gc
import inspect
import json
import math
import os
import sys
from dataclasses import replace
from importlib.util import find_spec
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
    """Differentiate a mixed objective on the archived equilibrium.

    Args:
        request (dict): Model, selected states, variables and signed terms.
        codes (dict): Compiled custom functions.
        directory (Path): Private exchange directory for this call.

    Returns:
        None. Writes named values and a flat float64 derivative for the design and bound model fields.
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
    with np.load(directory / "design.npz") as data:
        coordinates = torch.from_numpy(data["design"])
    fields = [model_field(model.definition, path) for path in request["fields"]]
    design = torch.cat(
        [coordinates, *(getattr(owner, key).flatten() for owner, key in fields)]
    )
    variables = {"geometry": {}, "feamodel": {}, "materials": {}}
    values = {}

    def bind(definition, leaf):
        """Bind independent direct inputs and physical fields on the same adjoint leaf.

        Args:
            definition (torchfea.AssemblyDefinition): Temporary assembly.
            leaf (torch.Tensor): Original coordinates followed by assembly fields.

        Returns:
            None. Retains shaped views only for this evaluation.
        """
        offset = 0
        for name, shape in request["blocks"]:
            group, component = name.split("/", 1)
            count = math.prod(shape)
            variables.setdefault(group, {})[component] = leaf.narrow(
                0, offset, count
            ).view(shape)
            offset += count
        for path in request["fields"]:
            owner, key = model_field(definition, path)
            original = getattr(owner, key)
            setattr(
                owner, key, leaf.narrow(0, offset, original.numel()).view_as(original)
            )
            offset += original.numel()
        if offset != leaf.numel():
            raise ValueError("Inconsistent design layout")

    # Share each requested derivative across callbacks on the same equilibrium.
    offsets = {}
    for spec in request["python"].values():
        for step in spec["steps"]:
            for load, selected in spec["loads"].items():
                block = offsets.setdefault(step, {}).setdefault(load, {})
                for index in selected:
                    block.setdefault(index, len(block))
    columns = {
        step: {load: list(block) for load, block in loads.items()}
        for step, loads in offsets.items()
    }

    def selected_state(step, state, loads):
        """Expose a callback's requested derivatives at their original task indices.

        Args:
            step (str): Selected equilibrium.
            state: TorchFEA state containing compact Jacobian blocks.
            loads (dict): Task columns requested by this callback.

        Returns:
            A state with zeroes in unrequested columns of the selected loads.
        """
        blocks = {}
        for load, selected in loads.items():
            compact = state.jacobian[load]
            positions = offsets[step][load]
            width = request["widths"][step][load]
            if len(selected) == width and list(positions) == list(range(width)):
                blocks[load] = compact
            else:
                block = compact.new_zeros((compact.shape[0], width))
                block[:, selected] = compact[:, [positions[i] for i in selected]]
                blocks[load] = block
        return replace(state, jacobian=blocks)

    def objective(states):
        """Combine signed responses on the same computation graph.

        Args:
            states (dict): Equilibrium states indexed by load case.

        Returns:
            torch.Tensor: Scalar objective before differentiation.
        """
        terms = {}
        for name, spec in request["python"].items():
            fn = functions[name]
            selected = {
                key: selected_state(key, states[key], spec["loads"])
                for key in spec["steps"]
            }
            value = (
                fn(selected, design=variables)
                if "design" in inspect.signature(fn).parameters
                else fn(selected)
            )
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

    # The displacement-only API requires a dependency on a solved GC. The general
    # API also accepts objectives depending exclusively on the design.
    if columns or not request["displacements"]:
        gradient = analyzer.get_jacobian_sensitivity(
            request["steps"], columns, design, bind, objective
        )
    else:
        gradient = analyzer.get_sensitivity(request["steps"], design, bind, objective)
    (directory / "values.json").write_text(json.dumps(values, allow_nan=False))
    np.savez(
        directory / "gradient.npz",
        gradient=gradient.detach().cpu().double().contiguous().numpy(),
    )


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
    # Preserve the callback import path previously supplied by Python's -c mode.
    if not sys.flags.safe_path:
        sys.path[0] = ""
    # Only this isolated interpreter exposes the bundled packages under the
    # public names used by user scripts, including their nested submodules.
    package = find_spec("morphopt")
    if package and package.origin:
        bindings = Path(package.origin).with_name("_vendor")
        if bindings.is_dir():
            sys.path.insert(0, str(bindings))
    serve(directory, int(sys.argv[1]), int(sys.argv[2]))
