from __future__ import annotations

from pathlib import Path
from types import SimpleNamespace

import numpy as np
import pytest
import torch
import torchfea

import morphopt
from morphopt.optcore.solver import Solver


def test_core_solver_restores_previous_iteration_for_warm_start(monkeypatch) -> None:
    loaded_paths: list[str] = []

    class Result:
        def __init__(self, value: float) -> None:
            self.gc = torch.tensor([value])
            self.converged = True

    def load(path: str) -> Result:
        loaded_paths.append(path)
        return Result(float(len(loaded_paths)))

    monkeypatch.setattr(torchfea.solver.StaticResult, "load", staticmethod(load))
    monkeypatch.setattr(
        morphopt,
        "controller",
        SimpleNamespace(
            history=SimpleNamespace(iteration=3),
            path_result="/tmp/morphopt-run",
        ),
    )
    solver = Solver(
        params=SimpleNamespace(
            geometry=SimpleNamespace(interfaces={"fixed": morphopt.BasePart()}),
            feamodel=SimpleNamespace(fea_steps_params={"compression": {}, "bending": {}}),
        ),
    )

    monkeypatch.setattr(Path, "is_file", lambda self: True)
    guess = solver._previous_solution()

    assert {name: step.tolist() for name, step in guess.items()} == {
        "compression": [1.0],
        "bending": [2.0],
    }
    assert loaded_paths == [
        "/tmp/morphopt-run/log/femodel&results/result_compression_iter_3.tres",
        "/tmp/morphopt-run/log/femodel&results/result_bending_iter_3.tres",
    ]


@pytest.mark.parametrize("iteration,variable", [(0, False), (3, True)])
def test_previous_solution_is_empty_for_first_iteration_or_variable_geometry(
    monkeypatch, iteration, variable
) -> None:
    def unexpected_load(path):
        pytest.fail(f"Must not load a previous result: {path}")

    monkeypatch.setattr(torchfea.solver.StaticResult, "load", staticmethod(unexpected_load))
    monkeypatch.setattr(
        morphopt,
        "controller",
        SimpleNamespace(
            history=SimpleNamespace(iteration=iteration),
            path_result="/tmp/morphopt-run",
        ),
    )
    part = morphopt.BoundaryPart() if variable else morphopt.BasePart()
    solver = Solver(
        params=SimpleNamespace(
            geometry=SimpleNamespace(interfaces={"fixed": morphopt.BasePart(), "part": part}),
            feamodel=SimpleNamespace(fea_steps_params={"compression": {}, "bending": {}}),
        )
    )

    assert solver._previous_solution() is None


@pytest.mark.parametrize("has_saved_result", [True, False])
def test_previous_solution_loads_saved_result_and_leaves_missing_step_empty(
    monkeypatch, tmp_path, has_saved_result, iteration_model
) -> None:
    directory = tmp_path / "log" / "femodel&results"
    directory.mkdir(parents=True)
    if has_saved_result:
        result = iteration_model[2]
        result.save(str(directory / "result_compression_iter_3.tres"))
    monkeypatch.setattr(
        morphopt,
        "controller",
        SimpleNamespace(
            history=SimpleNamespace(iteration=3),
            path_result=str(tmp_path),
        ),
    )
    solver = Solver(
        params=SimpleNamespace(
            geometry=SimpleNamespace(interfaces={"fixed": morphopt.BasePart()}),
            feamodel=SimpleNamespace(fea_steps_params={"compression": {}, "bending": {}}),
        )
    )

    guesses = solver._previous_solution()

    if has_saved_result:
        np.testing.assert_array_equal(guesses["compression"], result.gc.numpy())
        assert guesses["bending"] is None
    else:
        assert guesses is None
    # Geometry can become variable after an earlier solve; then even existing
    # saved results are ineligible as automatic initial guesses.
    solver.params.geometry.interfaces["fixed"].is_variable = True
    assert solver._previous_solution() is None


@pytest.mark.parametrize("variable", [False, True])
def test_part_interface_transfers_variable_marker_to_assembly(variable) -> None:
    class Part(morphopt.BasePart):
        def build_part(self, path_result=None, pools=None):
            return torchfea.part.PartDefinition(torchfea.part.PartParameters(torch.zeros((1, 3))))

    interface = Part(part_name="part")
    interface.is_variable = variable
    interface.initialize()
    assembly = torchfea.assembly.AssemblyDefinition()

    interface.add_to_assembly(assembly)

    assert assembly.get_part("part").is_variable is variable


@pytest.mark.parametrize("warm_start", [True, False])
def test_native_worker_groups_and_root_guesses(monkeypatch, iteration_model, warm_start):
    _, fe, previous = iteration_model
    model = morphopt.FEAParams()
    model.add_interface(model.BodyForce("C3D8", "body-1"), "body_force")
    for index, name in enumerate(["a", "b", "c", "d"], 1):
        model.add_step(name, {"body_force": [index * 0.001, 0, 0]})
    solver = Solver(
        params=SimpleNamespace(feamodel=model),
        num_process=2,
        task_step_list=[["c", "a"], ["b", "d"]],
    )
    solver.initialize()
    monkeypatch.setattr(morphopt, "controller", SimpleNamespace(objfun=SimpleNamespace(fe=fe)))
    guesses = {name: previous.gc.numpy() for name in "abcd"} if warm_start else {}
    dtype, device = torch.get_default_dtype(), torch.get_default_device()
    results = solver.solve(guesses)
    assert list(results) == list("abcd")
    assert fe.solver.options.worker_devices == ["cpu", "cpu"]
    assert [fe.solver.get_parent(name) for name in "abcd"] == ["c", None, None, "b"]
    assert all(result.converged for result in results.values())
    torch.testing.assert_close(results["b"].gc, previous.gc, atol=1e-7, rtol=1e-5)
    assert torch.get_default_dtype() == dtype and torch.get_default_device() == device


@pytest.mark.parametrize(
    "device",
    [
        "cpu",
        pytest.param(
            "cuda:0",
            marks=pytest.mark.skipif(not torch.cuda.is_available(), reason="CUDA unavailable"),
        ),
    ],
)
def test_two_worker_adjoint_matches_finite_difference(monkeypatch, tmp_path, device):
    from morphopt.optcore.objfunc import ObjectiveFunction
    from morphopt.postprocess._runtime import torch_defaults

    class Objective(ObjectiveFunction):
        def objective_function(self):
            return sum(
                self.motion(case, "tip")[0] + self.jacobian(case, "tip", "force")[0, 0]
                for case in self.fe_results
            )

    class Parameters:
        def obtain_design_sensitivity_vars(self, assembly):
            return {"materials": torch.tensor([10.0])}

        def modify_assembly(self, values, assembly):
            material = assembly.get_part("body").get_element("C3D8").get_material()
            material.parameters = torchfea.materials.LinearElasticParameters(
                values["materials"][0], 0.3
            )

    monkeypatch.setattr(morphopt, "controller", morphopt.Controller(str(tmp_path)))
    with torch_defaults(torch.float64, device):
        part = morphopt.BoxPart(length=1, height=1, depth=1, mesh_size=1, mesh_order=1).get_part()
        part.elements["C3D8"].add_material(
            torchfea.materials.LinearElasticDefinition(
                torchfea.materials.LinearElasticParameters(10.0, 0.3)
            )
        )
        model = torchfea.assembly.AssemblyDefinition()
        model.add_part(part, "body")
        model.add_instance(torchfea.assembly.InstanceDefinition("body"), "block")
        model.add_boundary(
            torchfea.boundarys.BoundaryConditionDefinition("block", "nodes_xmin"), "base"
        )
        model.add_reference_point(
            torchfea.assembly.ReferencePointDefinition(
                torchfea.assembly.ReferencePointParameters([1, 0.5, 0.5])
            ),
            "tip",
        )
        model.add_constraint(
            torchfea.constraints.CoupleDefinition("block", "nodes_xmax", "tip"), "rigid"
        )
        model.add_load(torchfea.loads.ConcentrateForceDefinition("tip"), "force")
        fe = torchfea.FEAController(
            model, torchfea.solver.StaticOptions(worker_devices=["cpu", "cpu"], tolerance=1e-8)
        )
        for case, force in [("a", 0.001), ("b", 0.002)]:
            fe.solver.add_step(
                torchfea.assembly.WorkCondition(
                    case, {"force": torchfea.loads.ConcentrateForceParameters([force, 0, 0])}
                )
            )
        fe.initialize()
        objective = Objective()
        objective.fe = fe
        objective.jacobian_needed = ["force"]
        params = Parameters()

        def evaluate(modulus):
            params.modify_assembly({"materials": torch.tensor([modulus])}, fe.definition)
            fe.initialize()
            objective.fe_results = {s.name: s for s in fe.solve()}
            return objective.evaluate().item()

        initial = evaluate(10.0)
        gradient = objective.sensitivity_analysis(params)["materials"]
        assert gradient.device == torch.device(device)
        derivative = gradient.item()
        assert objective.evaluate().item() == pytest.approx(initial)
        delta = 1e-3
        difference = (evaluate(10.0 + delta) - evaluate(10.0 - delta)) / (2 * delta)
        assert difference < 0
        assert derivative == pytest.approx(difference, rel=1e-5)
