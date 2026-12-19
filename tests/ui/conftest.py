"""Keep text assertions independent of the application's default locale."""

import os
from pathlib import Path

import pytest

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
if os.environ["QT_QPA_PLATFORM"] == "offscreen":
    os.environ.setdefault("PYVISTA_OFF_SCREEN", "true")

import morphopt
from morphopt.ui.i18n import localization, set_locale
from PySide6.QtCore import QCoreApplication, QEvent
from PySide6.QtWidgets import QApplication
from shiboken6 import ownedByPython


@pytest.fixture(scope="session", autouse=True)
def use_current_package_in_workers():
    """Launch subprocesses from the same checkout or wheel as the test runner."""
    with pytest.MonkeyPatch.context() as environment:
        environment.setenv(
            "PYTHONPATH",
            str(Path(morphopt.__file__).resolve().parents[1]),
            prepend=os.pathsep,
        )
        yield


@pytest.fixture(scope="session", autouse=True)
def ui_test_locale():
    previous = localization.locale
    set_locale("en-US")
    yield
    set_locale(previous)


@pytest.fixture(autouse=True)
def dispose_deferred_widgets():
    """Destroy each test's windows before PySide tears down their child widgets."""
    app = QApplication.instance()
    existing = set(app.topLevelWidgets()) if app is not None else set()
    yield
    app = QApplication.instance()
    if app is not None:
        for widget in app.topLevelWidgets():
            if (
                widget not in existing
                and widget.parent() is None
                and ownedByPython(widget)
            ):
                widget.deleteLater()
        QCoreApplication.sendPostedEvents(None, QEvent.Type.DeferredDelete)
        app.processEvents()


@pytest.fixture
def iteration_model(tmp_path):
    import json

    from morphopt._bindings import torchfea
    from morphopt.postprocess import IterationModel, cpu_torch_defaults
    from morphopt.ui.application import ProblemLibrary
    from morphopt.ui.application.part_mesh import build_part_mesh
    from morphopt.ui.model.node_types.parts import BoxPartNode

    folder = tmp_path / "optimization"
    saved = folder / "log" / "femodel&results"
    saved.mkdir(parents=True)
    with cpu_torch_defaults():
        node = BoxPartNode(
            name="box", length=1, height=1, depth=1, mesh_size=1, mesh_order=1
        )
        part = build_part_mesh(node, ProblemLibrary.create_blank())
        part.elements["C3D8"].set_materials(
            torchfea.materials.NeoHookeanDefinition(
                torchfea.materials.NeoHookeanParameters(1.0, 10.0)
            )
        )
        controller = torchfea.FEAController(
            options=torchfea.solver.StaticOptions(tolerance=1e-8)
        )
        controller.definition.add_part(part, "body")
        controller.definition.add_instance(
            torchfea.assembly.InstanceDefinition("body"), "body-1"
        )
        controller.definition.add_boundary(
            torchfea.boundarys.BoundaryConditionDefinition("body-1", "nodes_xmin"),
            "fixed",
        )
        controller.definition.add_load(
            torchfea.loads.BodyForceDefinition("body-1", "C3D8"),
            "body_force",
        )
        controller.solver.add_step(
            torchfea.assembly.WorkCondition(
                "0",
                {"body_force": torchfea.loads.BodyForceParameters([0.002, 0.0, 0.0])},
            )
        )
        (result,) = controller.solve()
        assert result.converged
        controller.save_model(saved / "femodel_3.tfea")
        result.save(saved / "result_0_iter_3.tres")
    (saved / "load_cases.json").write_text(json.dumps(["0", "7"]), encoding="utf-8")
    return IterationModel(str(folder), 3, "0"), controller, result


@pytest.fixture(scope="session")
def bending_results(tmp_path_factory):
    """Run two native steps once, then give each test a private copy of the files."""
    import json
    from pathlib import Path

    import morphopt

    template = Path(__file__).resolve().parents[2] / "example/03_bending_actuator.morph"
    task = json.loads(template.read_text(encoding="utf-8"))
    nodes = {n["kind"]: n for n in task["root"]["children"]}
    part = nodes["geometry"]["children"][0]
    part["params"]["fea_seed_size"] = 2.0
    for node in part["children"]:
        if node["kind"] == "surface":
            node["params"]["seed_size"] = 2.0
    nodes["updater"]["params"]["geometry"][0]["max_step_iter"] = 3
    root = tmp_path_factory.mktemp("bending")
    source = root / "case.morph"
    source.write_text(json.dumps(task), encoding="utf-8")
    return morphopt.run(source, device="cpu", iterations=2, output=root)


@pytest.fixture
def design_archive(tmp_path, bending_results):
    import shutil

    from morphopt.postprocess import OptimizationArchive

    archive = OptimizationArchive(tmp_path / "results")
    shutil.copytree(
        bending_results, archive.folder, ignore=shutil.ignore_patterns("morphopt")
    )
    return archive
