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
    fe = params.create_fea(torchfea.Assembly())
    fe.assembly.initialize()
    joint = fe.assembly.get_load("connector")
    assert type(joint).__name__ == kind
    params.process_fea(fe, "working")
    assert joint._parameters.tolist() == [100, 1, 0, 0, *direction]
    displacement = [torch.zeros_like(q) for q in fe.assembly._RGC]
    displacement[fe.assembly.get_reference_point("tip")._RGC_index][0] = 0.2
    assert -joint.get_potential_energy(displacement).item() == pytest.approx(translation_energy)
    params.process_fea(fe, "default")
    assert joint._parameters.tolist() == list(interface.default_values)


@pytest.mark.parametrize("kind, first, second", [
    ("SpringToGround", [3, 1, 2, 0, 0], [5, 2, 4, 0, 0]),
    ("SpringBetweenRPs", [3, 1], [5, 2]),
])
def test_spring_work_conditions_survive_case_switch_and_native_roundtrip(
    kind, first, second, tmp_path,
):
    """Worker case values restore the parent's physics and hash without modifying old cases."""
    from copy import deepcopy
    from morphopt.postprocess import cpu_torch_defaults
    from morphopt.ui.application.finite_element import FiniteElementSession
    from morphopt.ui.application.fields import load_value_fields

    with cpu_torch_defaults():
        params = FEAParams()
        params.add_interface(params.ReferencePoint([0, 0, 0]), "tip")
        params.add_interface(params.ReferencePoint([2, 0, 0]), "ground")
        spring = (params.SpringToGround("tip") if kind == "SpringToGround"
                  else params.SpringBetweenRPs("tip", "ground"))
        params.add_interface(spring, "spring")
        params.add_step("first", {"spring": first})
        params.add_step("second", {"spring": second})
        parent = params.create_fea(torchfea.Assembly())
        parent.initialize()
        worker = deepcopy(parent)
        params.process_fea(worker, "first")
        condition = worker.assembly.get_work_conditions()
        solved_hash = worker.get_model_hash()
        parent.assembly.set_work_conditions(deepcopy(condition))
        assert parent.get_model_hash() == solved_hash

        displacement = [torch.zeros_like(q) for q in parent.assembly._RGC]
        displacement[parent.assembly.get_reference_point("tip")._RGC_index][0] = 0.5
        assert -parent.assembly.get_load("spring").get_potential_energy(
            displacement
        ).item() == pytest.approx(0.375)

        # Sequential worker tasks must not overwrite a previously returned result's case.
        params.process_fea(worker, "second")
        assert condition.load_info["spring"].tolist() == first
        worker.assembly.set_work_conditions(deepcopy(condition))
        assert worker.get_model_hash() == solved_hash
        output = tmp_path / "model.npz"
        worker.save_model(str(output), if_save_source_code=False)
        restored = torchfea.load_model(str(output))
        assert restored.get_model_hash() == solved_hash
        assert restored.assembly.get_load("spring")._parameters.tolist() == first

        session = FiniteElementSession()
        try:
            session.controller = restored
            name, load_kind, _, _, values = session.load_values()[0]
            assert name == "spring"
            assert len(load_value_fields(load_kind)) == len(first)
            assert values.tolist() == first
        finally:
            session.close()
