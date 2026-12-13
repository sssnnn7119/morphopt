"""Joint definitions and named load cases reach the TorchFEA assembly."""

import pytest
import torch
import torchfea

from morphopt import FEAParams


@pytest.mark.parametrize("kind, direction, translation_energy", [
    ("SphericalJoint", [], 2.0),
    ("SingleDoFJoint", [1, 0, 0, 0, 0, 0], 0.0),
])
def test_joint_case_switch(kind, direction, translation_energy):
    params = FEAParams()
    for name, position in (("base", [0, 0, 0]), ("tip", [1, 0, 0])):
        params.add_interface(params.ReferencePoint(position), name)
    interface = getattr(params, kind)("base", "tip")
    params.add_interface(interface, "connector")
    params.add_step("default")
    params.add_step("working", {"connector": [100, 1, 0, 0, *direction]})
    fe = params.create_fea(torchfea.assembly.AssemblyDefinition())
    runtime = fe.initialize().get_runtime()
    joint = runtime.get_load("connector")
    assert type(joint).__name__ == kind + "Runtime"
    runtime.apply(None, params.work_condition("working"))
    assert joint.get_parameter_values().tolist() == [100, 1, 0, 0, *direction]
    gc = runtime.get_initial_gc()
    start, _ = runtime.get_rgc_slice("tip")
    gc[start] = 0.2
    assert runtime.total_potential_energy(gc).item() == pytest.approx(translation_energy)
    runtime.apply(None, params.work_condition("default"))
    assert joint.get_parameter_values().tolist() == list(interface.default_values)
