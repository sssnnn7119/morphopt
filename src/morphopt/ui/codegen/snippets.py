"""Composable FEA code snippets for the objective editor.

This module intentionally knows neither Qt widgets nor a specific optimization
problem type. It describes source text plus the values a UI must collect before
insertion.  The Objective editor resolves each parameter against the current
``ProblemDefinition`` and inserts the rendered source at the user's caret.
"""

from __future__ import annotations

from collections.abc import Mapping
from dataclasses import dataclass


@dataclass(frozen=True)
class SnippetParameter:
    """One model-backed selectable value needed to render a code snippet."""

    key: str
    label_key: str
    source: str
    default: object


@dataclass(frozen=True)
class CodeSnippet:
    """A source fragment that can be inserted into either objective code slot."""

    key: str
    name_key: str
    parameters: tuple[SnippetParameter, ...]
    source: str

    def render(self, values: Mapping[str, object] | None = None) -> str:
        """Fill named source placeholders with UI-selected parameter values.

        Args:
            values (Mapping[str, object] | None): Values aligned with the parameters or records
                processed by this interface.

        Returns:
            str: Fill named source placeholders with UI-selected parameter values.
        """
        defaults = {parameter.key: parameter.default for parameter in self.parameters}
        return self.source.format(**(defaults | dict(values or {})))


_LOAD_STEP = SnippetParameter("step_name", 'ui.snippets.parameters.step_name',
                              "load_steps", "load_case_1")
_INSTANCE = SnippetParameter("instance_name", 'ui.snippets.parameters.instance_name',
                             "instances", "final_model")
_REFERENCE_POINT = SnippetParameter("reference_point_name", 'ui.snippets.parameters.reference_point_name', "reference_points", "RP_head")
_AXIS = SnippetParameter("axis", 'ui.snippets.parameters.axis', "axis", 2)
_TRANSLATION_AXIS = SnippetParameter(
    "axis", 'ui.snippets.parameters.translation_axis', "translation_axis", 2)
_ROTATION_AXIS = SnippetParameter(
    "axis", 'ui.snippets.parameters.rotation_axis', "rotation_axis", 5)
_COMPONENT = SnippetParameter("component", 'ui.snippets.parameters.component',
                              "six_component", 2)
_ELEMENT = SnippetParameter("element_name", 'ui.snippets.parameters.element_name',
                            "elements", "C3D4")
_FORCE_LOAD = SnippetParameter(
    "force_load_name", 'ui.snippets.parameters.force_load_name',
    "force_loads", "force_RP_head")
_MOMENT_LOAD = SnippetParameter(
    "moment_load_name", 'ui.snippets.parameters.moment_load_name',
    "moment_loads", "moment_RP_head")


def shared_fea_snippets() -> tuple[CodeSnippet, ...]:
    """Return the standard finite-element data extraction snippets.

    Returns:
        tuple[CodeSnippet, ...]: The standard finite-element data extraction snippets.
    """
    instance_state = _instance_state_source()
    reference_point_state = _reference_point_state_source()
    return (
        CodeSnippet(
            "instance_displacement", 'ui.snippets.instance_displacement',
            (_LOAD_STEP, _INSTANCE),
            instance_state + "# node_displacement: [num_nodes, 3].\n",
        ),
        CodeSnippet(
            "reference_point_motion", 'ui.snippets.reference_point_motion',
            (_LOAD_STEP, _REFERENCE_POINT),
            reference_point_state + "# reference_point_motion: [Ux, Uy, Uz, Rx, Ry, Rz].\n",
        ),
        CodeSnippet(
            "end_effector_translation", 'ui.snippets.end_effector_translation',
            (_LOAD_STEP, _REFERENCE_POINT, _TRANSLATION_AXIS),
            reference_point_state + (
                "end_effector_translation = reference_point_motion[{axis}]\n"
                "# Translation component: X/Y/Z = 0/1/2.\n"
            ),
        ),
        CodeSnippet(
            "end_effector_rotation", 'ui.snippets.end_effector_rotation',
            (_LOAD_STEP, _REFERENCE_POINT, _ROTATION_AXIS),
            reference_point_state + (
                "end_effector_rotation = reference_point_motion[{axis}]\n"
                "# Rotation component: Rx/Ry/Rz = 3/4/5.\n"
            ),
        ),
        CodeSnippet(
            "instance_force", 'ui.snippets.instance_force',
            (_LOAD_STEP, _INSTANCE, _AXIS),
            instance_state + (
                "R = assembly.assemble_rgc_force(GC)\n"
                "start, end = assembly.get_rgc_slice(instance_name)\n"
                "node_force = R[start:end].reshape(-1, 3)\n"
                "axis = {axis}  # X/Y/Z = 0/1/2\n"
                "# node_force: [num_nodes, 3].\n"
            ),
        ),
        CodeSnippet(
            "reference_point_force", 'ui.snippets.reference_point_force',
            (_LOAD_STEP, _REFERENCE_POINT, _COMPONENT),
            reference_point_state + (
                "R = assembly.assemble_rgc_force(GC)\n"
                "start, end = assembly.get_rgc_slice(reference_point_name)\n"
                "reference_point_force = R[start:end]\n"
                "component = {component}  # Fx/Fy/Fz/Mx/My/Mz = 0..5\n"
                "# reference_point_force: [Fx, Fy, Fz, Mx, My, Mz].\n"
            ),
        ),
        CodeSnippet(
            "gaussian_energy_density", 'ui.snippets.gaussian_energy_density',
            (_LOAD_STEP, _INSTANCE, _ELEMENT),
            instance_state + (
                "element_name = {element_name!r}\n"
                "part_name = self.fe.definition.instances[instance_name].part_name\n"
                "element = assembly.get_part(part_name).get_element(element_name)\n"
                "local = node_displacement @ instance.get_rotation_matrix()\n"
                "energy_density = element.get_strain_energy_density(local)\n"
                "# energy_density: [num_elements, num_gaussian].\n"
            ),
        ),
        CodeSnippet(
            "gaussian_deformation_gradient", 'ui.snippets.gaussian_deformation_gradient',
            (_LOAD_STEP, _INSTANCE, _ELEMENT),
            instance_state + (
                "element_name = {element_name!r}\n"
                "part_name = self.fe.definition.instances[instance_name].part_name\n"
                "element = assembly.get_part(part_name).get_element(element_name)\n"
                "local = node_displacement @ instance.get_rotation_matrix()\n"
                "deformation_gradient = element.get_deformation_gradient(local)\n"
                "# deformation_gradient: [num_elements, num_gaussian, 3, 3].\n"
            ),
        ),
        CodeSnippet(
            "jacobian_6d_matrix", 'ui.snippets.jacobian_6d_matrix',
            (_LOAD_STEP, _REFERENCE_POINT, _FORCE_LOAD, _MOMENT_LOAD),
            _jacobian_6d_source() + (
                "# jacobian_6x6 maps force/moment parameters to the six RP DOFs.\n"
            ),
        ),
        CodeSnippet(
            "jacobian_translation_response", 'ui.snippets.jacobian_translation_response',
            (_LOAD_STEP, _REFERENCE_POINT, _FORCE_LOAD, _MOMENT_LOAD),
            _jacobian_6d_source() + (
                "translation_jacobian_norm = torch.linalg.matrix_norm(\n"
                "    jacobian_6x6[:3, :3], ord='fro')\n"
                "# Use this scalar in objective_function or get_metrics.\n"
            ),
        ),
        CodeSnippet(
            "jacobian_rotation_response", 'ui.snippets.jacobian_rotation_response',
            (_LOAD_STEP, _REFERENCE_POINT, _FORCE_LOAD, _MOMENT_LOAD),
            _jacobian_6d_source() + (
                "rotation_jacobian_norm = torch.linalg.matrix_norm(\n"
                "    jacobian_6x6[3:, 3:], ord='fro')\n"
                "# Use this scalar in objective_function or get_metrics.\n"
            ),
        ),
        CodeSnippet(
            "jacobian_6d_response", 'ui.snippets.jacobian_6d_response',
            (_LOAD_STEP, _REFERENCE_POINT, _FORCE_LOAD, _MOMENT_LOAD),
            _jacobian_6d_source() + (
                "jacobian_6d_norm = torch.linalg.matrix_norm(\n"
                "    jacobian_6x6, ord='fro')\n"
                "# Use this scalar in objective_function or get_metrics.\n"
            ),
        ),
    )


def _instance_state_source() -> str:
    """Generate a snippet that extracts instance translations.

    Returns:
        str: Python template with load-case and instance placeholders.
    """
    return (
        "# Change the load step and instance name for this extraction.\n"
        "step_name = {step_name!r}\n"
        "instance_name = {instance_name!r}\n"
        "assembly = self.assembly(step_name)\n"
        "GC = self.fe_results[step_name].gc.to(assembly.device)\n"
        "instance = assembly.get_instance(instance_name)\n"
        "node_displacement = self.motion(step_name, instance_name)\n"
    )


def _reference_point_state_source() -> str:
    """Generate a snippet that extracts reference-point motion.

    Returns:
        str: Python template with load-case and reference-point placeholders.
    """
    return (
        "# Change the load step and reference-point name for this extraction.\n"
        "step_name = {step_name!r}\n"
        "reference_point_name = {reference_point_name!r}\n"
        "assembly = self.assembly(step_name)\n"
        "GC = self.fe_results[step_name].gc.to(assembly.device)\n"
        "reference_point = assembly.get_reference_point(reference_point_name)\n"
        "reference_point_motion = self.motion(step_name, reference_point_name)\n"
    )


def _jacobian_6d_source() -> str:
    """Build the shared force/moment Jacobian extraction fragment.

    Returns:
        str: Python source combining force and moment derivatives into a six-column response.
    """
    return (
        "# Before using this snippet, add a concentrated force and moment at the selected RP.\n"
        "# The selected RP determines the Jacobian output rows in GC space.\n"
        "# Also select both load names manually in Objective > Jacobian needed.\n"
        "import torch\n"
        "step_name = {step_name!r}\n"
        "reference_point_name = {reference_point_name!r}\n"
        "force_load_name = {force_load_name!r}\n"
        "moment_load_name = {moment_load_name!r}\n"
        "force_jacobian = self.jacobian(step_name, reference_point_name, force_load_name)\n"
        "moment_jacobian = self.jacobian(step_name, reference_point_name, moment_load_name)\n"
        "jacobian_6x6 = torch.cat((force_jacobian, moment_jacobian), dim=1)\n"
    )
