"""SIMP design updates use native Definitions and retain their physical sensitivities."""

import pytest
import torch

import morphopt
from morphopt.optcore.modelparams.materials import MaterialModels
from morphopt.postprocess import cpu_torch_defaults
from morphopt.utils.gradient_check import _run_once


@pytest.mark.parametrize("void_penalty", [0.0, 0.05])
def test_simp_sensitivity_matches_rebuilt_finite_difference(tmp_path, monkeypatch, void_penalty):
    class Objective(morphopt.ObjectiveFunction):
        def objective_function(self):
            return self.motion("load", "body")[:, 0].mean()

    with cpu_torch_defaults():
        geometry = morphopt.GeometryParams()
        geometry.add_interface(morphopt.BoxPart(
            length=1, height=1, depth=1, mesh_size=1, mesh_order=1,
        ), name="body")
        loads = morphopt.FEAParams()
        loads.add_interface(loads.BoundaryCondition("body", "nodes_xmin"), "fixed")
        loads.add_interface(loads.BodyForce("C3D8", "body"), "force")
        loads.add_step("load", {"force": [0.001, 0, 0]})
        material = morphopt.SIMP_BSPFieldMaterials(
            mumax=1, kappamax=10, simp_ratio_min=0.01,
            bounding_box=[0, 1, 0, 1, 0, 1], simp_field_resolution=0.5, degree=1,
            material_parameters=MaterialModels.NeoHookeanParams(mu=1, kappa=10),
            part_name="body", initial_ratio=0.5, voidpenalfactor=void_penalty,
        )
        materials = morphopt.MaterialsParams()
        materials.add_interface(material, name="density")
        params = morphopt.Params(geometry, loads, materials)
        params.initialize()
        model = params.create_feamodel(path_result=str(tmp_path))
        objective = Objective()
        objective.fe = model
        owner = morphopt.Controller(str(tmp_path))
        owner.objfun, owner.params = objective, params
        owner.solver = morphopt.Solver(params)
        owner.solver.initialize()
        monkeypatch.setattr(morphopt, "controller", owner)
        objective.fe_results = owner.solver.solve({})
        assert objective.evaluate().item() > 0
        original = params.obtain_design_sensitivity_vars(model.assembly)
        gradient = objective.sensitivity_analysis(params)["materials"]
        assert gradient.norm() > 0
        selected = gradient.abs().argmax()
        epsilon = 1e-4
        values = []
        for sign in (1, -1):
            trial = {key: value.clone() for key, value in original.items()}
            trial["materials"][selected] += sign * epsilon
            values.append(_run_once(owner, model, trial).item())
        finite_difference = gradient.new_tensor((values[0] - values[1]) / (2 * epsilon))
        torch.testing.assert_close(gradient[selected], finite_difference, rtol=1e-4, atol=1e-9)
