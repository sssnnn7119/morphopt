"""Composable TorchFEA response snippets for the inline Python objective editor."""

from __future__ import annotations

from collections.abc import Mapping
from dataclasses import dataclass
from textwrap import indent


@dataclass(frozen=True)
class SnippetParameter:
    """One model-backed selectable value needed to render a code snippet."""

    key: str
    label_key: str
    source: str
    default: object


@dataclass(frozen=True)
class CodeSnippet:
    """A response calculation and one possible scalar objective using it."""

    key: str
    parameters: tuple[SnippetParameter, ...]
    source: str
    result: str

    @property
    def name_key(self) -> str:
        """Return the translation key for the template picker."""
        return f"ui.snippets.{self.key}"

    def render(
        self, values: Mapping[str, object] | None = None, states: str = "states"
    ) -> str:
        """Render a response calculation inside an existing callback.

        Args:
            values: Model names and component indices chosen in the dialog.
            states: Name of the callback's first positional parameter.

        Returns:
            Unindented source with model names quoted as Python literals.
        """
        parameters = {item.key: item.default for item in self.parameters}
        parameters.update(values or {})
        return self.source.format(states=states, **parameters)

    def script(self, values: Mapping[str, object], function: str) -> str:
        """Build a runnable objective from a template for a fresh variable.

        Args:
            values: Model names and component indices chosen in the dialog.
            function: Name of the callback to expose to the kernel.

        Returns:
            Python module returning a differentiable scalar response.
        """
        return callback_source(
            function, self.render(values) + f"return {self.result}\n"
        )


def callback_source(function: str, body: str) -> str:
    """Wrap an objective body in the TorchFEA Python callback signature.

    Args:
        function: Name of the callback in the task.
        body: Unindented Python statements including a scalar return.

    Returns:
        Complete source for an inline Python variable.
    """
    return (
        "import torch\nimport torchfea\n\n\n"
        f"def {function}(states: dict[str, torchfea.StaticSensitivityState]) -> torch.Tensor:\n"
        + indent(body, "    ")
    )


def shared_fea_snippets() -> tuple[CodeSnippet, ...]:
    """Return the model-backed response templates offered by the editor.

    Returns:
        Displacement, force, Gaussian-point and Jacobian calculations.
    """
    step = SnippetParameter(
        "step_name", "ui.snippets.parameters.step_name", "load_steps", "load_case_1"
    )
    instance = SnippetParameter(
        "instance_name", "ui.snippets.parameters.instance_name", "instances", ""
    )
    point = SnippetParameter(
        "reference_point_name",
        "ui.snippets.parameters.reference_point_name",
        "reference_points",
        "",
    )
    axis = SnippetParameter("axis", "ui.snippets.parameters.axis", "axis", 2)
    translation = SnippetParameter(
        "axis", "ui.snippets.parameters.translation_axis", "translation_axis", 2
    )
    rotation = SnippetParameter(
        "axis", "ui.snippets.parameters.rotation_axis", "rotation_axis", 5
    )
    component = SnippetParameter(
        "component", "ui.snippets.parameters.component", "six_component", 2
    )
    element = SnippetParameter(
        "element_name", "ui.snippets.parameters.element_name", "elements", ""
    )
    force = SnippetParameter(
        "force_load_name", "ui.snippets.parameters.force_load_name", "force_loads", ""
    )
    moment = SnippetParameter(
        "moment_load_name",
        "ui.snippets.parameters.moment_load_name",
        "moment_loads",
        "",
    )

    state = "step_state = {states}[{step_name!r}]\nstep_assembly = step_state.apply()\n"
    instance_block = (
        state
        + "step_start, step_end = step_assembly.get_rgc_slice({instance_name!r})\n"
    )
    rp_block = (
        state
        + "step_start, step_end = step_assembly.get_rgc_slice({reference_point_name!r})\n"
    )
    motion = rp_block + (
        "# Ux, Uy, Uz, Rx, Ry, Rz\n"
        "reference_point_motion = step_assembly.gc_to_rgc(step_state.gc)[step_start:step_end]\n"
    )
    gaussian = state + (
        "instance = step_assembly.get_instance({instance_name!r})\n"
        "element_name = {element_name!r}\n"
        "element = instance.get_part().get_element(element_name)\n"
        "local = instance.get_local_displacement(step_assembly.gc_to_rgc(step_state.gc))\n"
    )
    loads = (step, point, force, moment)
    jacobian = rp_block + (
        "from torch import cat\n"
        "# Map independent GC rows to the RP and leave fixed components at zero.\n"
        "rows = step_assembly.get_free_rgc_indices()\n"
        "keep = (rows >= step_start) & (rows < step_end)\n"
        "columns = cat((step_state.jacobian[{force_load_name!r}][keep],\n"
        "               step_state.jacobian[{moment_load_name!r}][keep]), dim=1)\n"
        "jacobian_6x6 = columns.new_zeros((6, 6)).index_copy(0, rows[keep] - step_start, columns)\n"
    )
    return (
        CodeSnippet(
            "instance_displacement",
            (step, instance),
            instance_block
            + "node_displacement = step_assembly.gc_to_rgc(step_state.gc)[step_start:step_end].reshape(-1, 3)\n",
            "node_displacement.norm()",
        ),
        CodeSnippet(
            "reference_point_motion",
            (step, point),
            motion,
            "reference_point_motion.norm()",
        ),
        CodeSnippet(
            "end_effector_translation",
            (step, point, translation),
            motion + "end_effector_translation = reference_point_motion[{axis}]\n",
            "end_effector_translation",
        ),
        CodeSnippet(
            "end_effector_rotation",
            (step, point, rotation),
            motion + "end_effector_rotation = reference_point_motion[{axis}]\n",
            "end_effector_rotation",
        ),
        CodeSnippet(
            "instance_force",
            (step, instance, axis),
            instance_block
            + (
                "node_force = step_assembly.assemble_rgc_force(step_state.gc)[step_start:step_end].reshape(-1, 3)\n"
                "force_component = node_force[:, {axis}]\n"
            ),
            "force_component.sum()",
        ),
        CodeSnippet(
            "reference_point_force",
            (step, point, component),
            rp_block
            + (
                "reference_point_force = step_assembly.assemble_rgc_force(step_state.gc)[step_start:step_end]\n"
                "force_component = reference_point_force[{component}]\n"
            ),
            "force_component",
        ),
        CodeSnippet(
            "gaussian_energy_density",
            (step, instance, element),
            gaussian + "energy_density = element.get_strain_energy_density(local)\n",
            "energy_density.mean()",
        ),
        CodeSnippet(
            "gaussian_deformation_gradient",
            (step, instance, element),
            gaussian
            + "deformation_gradient = element.get_deformation_gradient(local)\n",
            "deformation_gradient.norm()",
        ),
        CodeSnippet("jacobian_6d_matrix", loads, jacobian, "jacobian_6x6[0, 0]"),
        CodeSnippet(
            "jacobian_translation_response",
            loads,
            jacobian + "translation_jacobian_norm = jacobian_6x6[:3, :3].norm()\n",
            "translation_jacobian_norm",
        ),
        CodeSnippet(
            "jacobian_rotation_response",
            loads,
            jacobian + "rotation_jacobian_norm = jacobian_6x6[3:, 3:].norm()\n",
            "rotation_jacobian_norm",
        ),
        CodeSnippet(
            "jacobian_6d_response",
            loads,
            jacobian + "jacobian_6d_norm = jacobian_6x6.norm()\n",
            "jacobian_6d_norm",
        ),
    )
