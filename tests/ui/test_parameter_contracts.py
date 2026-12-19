"""Exercise UI parameter contracts through native tasks and geometry previews."""

from __future__ import annotations

import base64
import subprocess
from pathlib import Path

import numpy as np
import pytest
import pyvista as pv
from morphopt import check
from morphopt._bindings import cad
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.application.cad import cad_part_from_node
from morphopt.ui.application.fields import fields_for_node
from morphopt.ui.application.part_mesh import build_part_mesh
from morphopt.ui.application.updaters import updater_item
from morphopt.ui.i18n import LocalizationManager
from morphopt.ui.model import registry as R
from morphopt.ui.model.configuration import symmetry_constraint
from morphopt.ui.model.fields import field_defaults
from morphopt.ui.model.material_models import MATERIAL_MODEL_CHOICES
from morphopt.ui.model.node_types.parts import BoundaryPartNode, CADPartNode
from morphopt.ui.model.problem import (
    CADOperationNode,
    FEAComponentNode,
    PartNode,
    SurfaceNode,
)


@pytest.fixture
def bending():
    path = Path(__file__).resolve().parents[2] / "example/03_bending_actuator.morph"
    return ProblemLibrary.load(path, issues=[])


def checked_round_trip(problem, tmp_path):
    path = ProblemLibrary.save(problem, tmp_path / "task.morph")
    check(path)
    return ProblemLibrary.load(path, issues=[])


@pytest.mark.parametrize("kind,spec", R.SURFACE_TYPES.items())
def test_surface_fields_reach_native_mesh(kind, spec, tmp_path):
    if kind == "mesh_surface":
        filename = tmp_path / "boundary.stl"
        pv.Cube().triangulate().save(filename)
        params = {"path_stl": str(filename)}
    else:
        params = {"r0": 2.0, "seed_size": 0.8, "init_location": [1.0, 2.0, 3.0]}
        if kind.endswith("cylinder"):
            params["length"] = 12.0
    surface = SurfaceNode.create(kind, **params)
    encoded = surface.to_dict()["params"]
    assert "flip" not in encoded
    assert surface.is_updatable is (kind != "mesh_surface")
    with pytest.raises(ValueError):
        SurfaceNode.create(kind, flip=True)
    for field in spec.fields:
        assert encoded[field.key] == surface.get_field(field.key)
    part = BoundaryPartNode(name="body", fea_seed_size=1.0, mesh_order=1)
    part.add_surface(surface)
    model = build_part_mesh(part, ProblemLibrary.create_blank())
    assert "surface_0_All" in model.surfaces
    assert np.isfinite(model.parameters.nodes.numpy()).all()


@pytest.mark.parametrize("kind,spec", R.PART_TYPES.items())
def test_part_fields_survive_persistence(kind, spec):
    part = PartNode.create(kind, name="body")
    for field in spec.fields:
        if part.get_field(field.key) == "":
            part.set_field(field.key, "selected")
    params = part.to_dict()["params"]
    assert params["type"] == kind
    restored = PartNode.from_dict(part.to_dict())
    assert isinstance(restored, spec)
    for field in spec.fields:
        assert (
            params[field.key]
            == restored.get_field(field.key)
            == part.get_field(field.key)
        )


def test_load_fields_and_amplitude_counts_match_native_parser(bending, tmp_path):
    values = {
        "instance_name": "actuator-1",
        "instance_name1": "actuator-1",
        "instance_name2": "actuator-1",
        "rp_name": "RP_1",
        "rp_name1": "RP_1",
        "rp_name2": "test_ReferencePoint",
        "surface_name": "surface_0_All",
        "surface_name1": "surface_0_All",
        "surface_name2": "surface_1_All",
        "set_nodes_name": "surface_0_Head",
        "element_name": "C3D4",
        "obj_name": "RP_1",
        "penalty_distance_f": 1.5e-5,
        "penalty_threshold_h": 2.5,
        "penalty_factor_f": 24.0,
    }
    inputs = {}
    for kind in sorted(R.LOAD_TYPES, key=lambda name: name != "ReferencePoint"):
        spec = R.LOAD_TYPES[kind]
        params = {
            field.key: values[field.key] for field in spec.fields if field.key in values
        }
        name = f"test_{kind}"
        component = FEAComponentNode.create(kind, name=name, **params)
        inputs[name] = {
            "type": kind,
            **{f.key: component.get_field(f.key) for f in spec.fields},
        }
        bending.add_component(component)
        if spec.num_values:
            bending.steps.step_values["load_case_1"][component] = [
                0.0
            ] * spec.num_values
    restored = checked_round_trip(bending, tmp_path)
    actual = {node.name: node.to_dict()["params"] for node in restored.fea_components()}
    for name, params in inputs.items():
        assert actual[name] == params
    pressure = next(
        node for node in bending.fea_components() if node.name == "test_Pressure"
    )
    bending.steps.step_values["load_case_1"][pressure] = [1.0, 2.0]
    with pytest.raises(subprocess.CalledProcessError):
        check(ProblemLibrary.save(bending, tmp_path / "invalid.morph"))


@pytest.mark.parametrize(
    "kind",
    next(
        field.choices
        for field in R.LOAD_TYPES["PenaltyDoF"].fields
        if field.key == "obj_type"
    ),
)
def test_penalty_object_type_choices_are_supported_by_assembly(kind, bending, tmp_path):
    name = bending.instance_names()[0] if kind == "instance" else "RP_1"
    obj = FEAComponentNode.create(
        "PenaltyDoF", name="penalty", obj_type=kind, obj_name=name, s=1
    )
    bending.add_component(obj)
    bending.steps.step_values["load_case_1"][obj] = [1.0, 0.0]
    restored = checked_round_trip(bending, tmp_path)
    penalty = next(node for node in restored.fea_components() if node.name == "penalty")
    assert (penalty.obj_name, penalty.obj_type, penalty.s) == (name, kind, 1)


@pytest.mark.parametrize("kind,spec", R.CAD_OPERATION_TYPES.items())
def test_cad_fields_reach_native_operation(kind, spec):
    operation = CADOperationNode.create(kind, operation_id="feature")
    for field in spec.fields:
        if field.type in {"combo", "str"}:
            operation.set_field(field.key, f"selected_{field.key}")
    if kind == "StepImport":
        operation.data = base64.b64encode(b"STEP payload").decode("ascii")
    part = CADPartNode(name="cad", children=[operation])
    actual = cad_part_from_node(part).operations[0]
    assert isinstance(actual, getattr(cad, kind))
    assert actual.id == operation.operation_id
    if kind == "StepImport":
        assert actual.step == "STEP payload"
    else:
        for field in spec.fields:
            assert getattr(actual, field.key) == operation.get_field(field.key)


UPDATER_ITEMS = [
    (category, kind, spec)
    for category, catalog in R.UPDATER_CATALOG.items()
    for kind, spec in catalog.items()
]


@pytest.mark.parametrize("category,kind,spec", UPDATER_ITEMS)
def test_updater_term_fields_reach_native_parser(
    category, kind, spec, bending, tmp_path
):
    problem = bending if spec.group == "geometry" else ProblemLibrary.create("simp")
    key = "objective_functions" if category == "objectives" else category
    item = updater_item(kind, category)
    assert item["params"] == field_defaults(spec.fields)
    if kind == "VolFrac":
        item["params"]["elementname"] = "C3D8"
    getattr(problem.updater, spec.group)[0][key] = [item]
    restored = checked_round_trip(problem, tmp_path)
    assert getattr(restored.updater, spec.group)[0][key] == [item]


@pytest.mark.parametrize(
    "kind,group",
    [("QuadraticShapeDerivative", "geometry"), ("QuadraticSensitivity", "materials")],
)
def test_quadratic_surrogate_ui_edit_and_round_trip(kind, group, tmp_path):
    from morphopt.ui.widgets.param_form import ParamForm
    from PySide6.QtWidgets import QApplication

    app = QApplication.instance() or QApplication([])
    item = updater_item(kind, "objectives")
    spec = R.UPDATER_CATALOG["objectives"][kind]
    form = ParamForm(item["params"], spec.fields)
    memory = form.controls["memory_size"]
    memory.setText("4")
    memory.editingFinished.emit()
    app.processEvents()
    assert item["params"]["memory_size"] == 4
    problem = ProblemLibrary.create("shapeopt" if group == "geometry" else "simp")
    getattr(problem.updater, group)[0]["objective_functions"] = [item]
    loaded = checked_round_trip(problem, tmp_path)
    assert getattr(loaded.updater, group)[0]["objective_functions"] == [item]
    form.close()


@pytest.mark.parametrize(
    "kind,parameters",
    [
        ("ShapeDerivative", {}),
        ("QuadraticShapeDerivative", {"memory_size": 10}),
        ("Sensitivity", {}),
        ("QuadraticSensitivity", {"memory_size": 10}),
    ],
)
def test_physical_objective_ui_has_no_sensitivity_scaling(kind, parameters):
    item = updater_item(kind, "objectives")
    assert item["params"] == parameters
    spec = R.UPDATER_CATALOG["objectives"][kind]
    assert {field.key for field in spec.fields} == set(parameters)


@pytest.mark.parametrize("kind,spec", R.SURFACE_SYMMETRY_CONSTRAINTS.items())
def test_symmetry_fields_reach_surface_owned_constraint(kind, spec, bending, tmp_path):
    part = bending.parts()[0]
    surface_kind = "bsp_cylinder" if spec.factory == "BSP" else "cpgeo_cylinder"
    part.surfaces = [
        SurfaceNode.create(surface_kind, r0=radius) for radius in (8.0, 3.0)
    ]
    item = symmetry_constraint(kind)
    item["surface_index"] = 0
    if spec.related_surface:
        item["related_surface_index"] = 1
    assert kind in R.available_surface_symmetry_types([surface_kind, surface_kind])
    assert item["params"] == field_defaults(spec.fields)
    bending.updater.geometry[0]["symmetry_constraints"] = [item]
    restored = checked_round_trip(bending, tmp_path)
    assert restored.updater.geometry[0]["symmetry_constraints"] == [item]


def test_bsp_axial_alignment_is_independent_of_circumferential_rotation():
    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    surface = SurfaceNode.create("bsp_cylinder", r0=2.0, length=12.0, seed_size=0.9)
    part.surfaces = [surface]
    rotation = dict(symmetry_constraint("BspRotation", order=5), surface_index=0)
    periodic = dict(symmetry_constraint("BspZPeriodic", periods=3), surface_index=0)
    problem.updater.geometry[0]["symmetry_constraints"] = [rotation, periodic]
    first = build_part_mesh(part, problem)
    periodic["params"]["periods"] = 5
    second = build_part_mesh(part, problem)
    assert "BspRotation" not in R.available_surface_symmetry_types(["cpgeo_cylinder"])
    assert len(first.node_sets["surface_0_Head"]) == len(
        second.node_sets["surface_0_Head"]
    )
    assert (len(first.node_sets["surface_0_Head"]) - 1) % 5 == 0
    assert len(first.node_sets["surface_0_All"]) < len(
        second.node_sets["surface_0_All"]
    )
    assert (surface.num_U_ratio, surface.num_V_ratio) == (1, 1)


@pytest.mark.parametrize("material_type", R.MATERIAL_TYPES)
@pytest.mark.parametrize("model", MATERIAL_MODEL_CHOICES)
def test_every_visible_material_field_reaches_native_parser(
    material_type, model, tmp_path
):
    simp = material_type == "SIMP_BSPFieldMaterials"
    problem = ProblemLibrary.create("simp" if simp else "shapeopt")
    material = problem.material_nodes()[0]
    assert isinstance(material, R.MATERIAL_TYPES[material_type])
    material.material_model = model
    visible, _ = fields_for_node(material, problem)
    visible_keys = {field.key for field in visible}
    if simp:
        assert {
            "bounding_box",
            "simp_field_resolution",
            "degree",
            "initial_ratio",
            "simp_ratio_min",
            "voidpenalfactor",
            "materialpenalty",
        } <= visible_keys
        if model in ("NeoHookean", "NeoHookeanLnJ"):
            assert {"mumax", "kappamax"} <= visible_keys
            assert not {"mu", "kappa"} & visible_keys
    restored = checked_round_trip(problem, tmp_path).material_nodes()[0]
    for field in visible:
        assert restored.get_field(field.key) == material.get_field(field.key), field.key


def test_solver_task_groups_round_trip_without_runtime_devices(bending, tmp_path):
    groups = [["load_case_2"], ["load_case_1"]]
    bending.solver.task_step_list = groups
    solver = checked_round_trip(bending, tmp_path).solver
    assert solver.to_dict()["params"] == {"task_step_list": groups}


def test_parameter_form_shows_code_field_and_fairness_help():
    from morphopt.ui.widgets.param_form import ParamForm
    from PySide6.QtWidgets import QApplication, QLabel

    app = QApplication.instance() or QApplication([])
    fields = R.UPDATER_CONSTRAINTS["Fairness"].fields
    form = ParamForm(field_defaults(fields), fields)
    for key in ("max_curvature",):
        tooltip = form.controls[key].toolTip()
        assert key in tooltip
        assert "Fairness" in tooltip
        assert any(label.toolTip() == tooltip for label in form.findChildren(QLabel))
    form.close()
    app.processEvents()


def test_fairness_threshold_labels_and_help_are_defined_in_each_locale():
    manager = LocalizationManager()
    for locale in ("zh-CN", "en-US"):
        table = manager.load_locale(locale)
        for catalog in (
            R.SURFACE_TYPES,
            R.PART_TYPES,
            R.LOAD_TYPES,
            R.MATERIAL_TYPES,
            R.CAD_OPERATION_TYPES,
            R.SURFACE_SYMMETRY_CONSTRAINTS,
            R.UPDATER_OBJECTIVES,
            R.UPDATER_CONSTRAINTS,
        ):
            for spec in catalog.values():
                assert spec.label_key in table
                for field in spec.fields:
                    assert field.label_key in table
                    if field.doc_key:
                        assert field.doc_key in table
        for key in ("max_curvature",):
            field = next(
                f for f in R.UPDATER_CONSTRAINTS["Fairness"].fields if f.key == key
            )
            assert "Fairness" in table[field.doc_key]
        assert not any(
            "每次迭代允许的最大" in value
            for key, value in table.items()
            if key.startswith("ui.schema.fields.max")
        )


def test_global_fairness_limit_round_trip_through_ui_and_native_parser(tmp_path):
    from morphopt.ui.widgets.param_form import ParamForm
    from morphopt.ui.widgets.updater_editor import UpdaterEditor
    from PySide6.QtWidgets import QApplication

    app = QApplication.instance() or QApplication([])
    problem = ProblemLibrary.create("shapeopt")
    editor = UpdaterEditor()
    editor.edit_node(problem.updater, problem)
    form = next(
        form
        for form in editor.findChildren(ParamForm)
        if "max_curvature" in form.controls
    )
    assert set(form.controls) == {"max_curvature"}
    limit = form.controls["max_curvature"]
    limit.setText("0.6")
    limit.editingFinished.emit()
    loaded = checked_round_trip(problem, tmp_path)
    from morphopt.ui.application.validation import DefinitionValidation

    validation = DefinitionValidation(loaded)
    validation.updaters()
    config = loaded.updater.geometry[0]
    item = next(item for item in config["constraints"] if item["type"] == "Fairness")
    assert item["params"] == {"max_curvature": 0.6}
    assert id(item) not in validation.errors
    editor.close()
    app.processEvents()


@pytest.mark.parametrize("parameters", [{"max_curvature": 0}, {"max_curvature": -1}])
def test_invalid_fairness_definition_is_marked_in_the_model_tree(parameters):
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    item = next(
        item
        for item in problem.updater.geometry[0]["constraints"]
        if item["type"] == "Fairness"
    )
    item["params"].update(parameters)
    validation = DefinitionValidation(problem)
    validation.updaters()
    assert id(item) in validation.errors


@pytest.mark.parametrize(
    "surface_type,factor",
    [("bsp_cylinder", 1), ("cpgeo_cylinder", 1), ("cpgeo_sphere", 2)],
)
@pytest.mark.parametrize(
    "limit_ratio,invalid", [(0.9, True), (1.0, False), (1.1, False)]
)
def test_fairness_checks_initial_analytic_curvature(
    surface_type, factor, limit_ratio, invalid
):
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    surface = SurfaceNode.create(surface_type, r0=2.0)
    if surface_type != "cpgeo_sphere":
        surface.perturbation_L = -1.0
    part.surfaces = [surface]
    config = problem.updater.geometry[0]
    config["symmetry_constraints"] = []
    item = {"type": "Fairness", "params": {"max_curvature": factor / 4 * limit_ratio}}
    config["constraints"] = [item]
    validation = DefinitionValidation(problem)
    validation.updaters()
    assert (id(item) in validation.errors) is invalid
    assert (id(surface) in validation.errors) is invalid


@pytest.mark.parametrize(
    "surface_type", ["bsp_cylinder", "cpgeo_cylinder", "cpgeo_sphere"]
)
@pytest.mark.parametrize("radius", [0.0, -1.0])
def test_nonpositive_surface_radius_is_invalid_without_fairness(surface_type, radius):
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    problem.updater.geometry[0]["constraints"] = []
    surface = SurfaceNode.create(surface_type, r0=radius)
    validation = DefinitionValidation(problem)
    validation.node(surface)
    assert id(surface) in validation.errors
    assert len(validation.errors[id(surface)]) == 1


@pytest.mark.parametrize("setting", ["fixed", "unknown_wavelength", "expression"])
def test_initial_curvature_does_not_guess_unknown_or_unconstrained_geometry(setting):
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    surface = SurfaceNode.create("bsp_cylinder", r0=2.0, perturbation_L=-1.0)
    if setting == "fixed":
        surface.is_updatable = False
    elif setting == "unknown_wavelength":
        surface.perturbation_L = "compute_wavelength()"
    else:
        surface.r0 = "compute_radius()"
    part.surfaces = [surface]
    item = {"type": "Fairness", "params": {"max_curvature": 0.1}}
    validation = DefinitionValidation(problem)
    validation.initial_curvature(item, part, 0.1)
    assert not validation.errors


@pytest.mark.parametrize("surface_type", ["bsp_cylinder", "cpgeo_cylinder"])
@pytest.mark.parametrize("wavelength", [10.0, 0.5])
@pytest.mark.parametrize("limit_ratio,invalid", [(0.9, True), (1.1, False)])
def test_initial_curvature_checks_the_perturbed_cylinder_crest(
    surface_type, wavelength, limit_ratio, invalid
):
    from morphopt.constants import CONSTANT
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    radius = 2.0
    surface = SurfaceNode.create(surface_type, r0=radius, perturbation_L=wavelength)
    part.surfaces = [surface]
    ratio = CONSTANT.KERNEL.SURFACE.CYLINDER_INITIAL_PERTURBATION_RATIO
    estimate = (radius * (1 + ratio)) ** -2 + (
        radius * ratio * (2 * np.pi / wavelength) ** 2
    ) ** 2
    item = {"type": "Fairness", "params": {"max_curvature": estimate * limit_ratio}}
    validation = DefinitionValidation(problem)
    validation.initial_curvature(item, part, estimate * limit_ratio)
    assert (id(item) in validation.errors) is invalid
    assert (id(surface) in validation.errors) is invalid


def test_bsp_perturbation_does_not_hide_a_small_initial_radius():
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    surface = SurfaceNode.create("bsp_cylinder", r0=0.5, perturbation_L=10.0)
    part.surfaces = [surface]
    assert surface.perturbation_L > 0
    item = {"type": "Fairness", "params": {"max_curvature": 1.0}}
    validation = DefinitionValidation(problem)
    validation.initial_curvature(item, part, 1.0)
    assert id(item) in validation.errors
    assert id(surface) in validation.errors


@pytest.mark.parametrize("surface_type", ["bsp_cylinder", "cpgeo_cylinder"])
def test_fairness_uses_identical_curvature_only_fields(surface_type):
    from morphopt.ui.application.validation import DefinitionValidation
    from morphopt.ui.widgets.param_form import ParamForm
    from morphopt.ui.widgets.updater_editor import UpdaterEditor
    from PySide6.QtWidgets import QApplication

    app = QApplication.instance() or QApplication([])
    problem = ProblemLibrary.create("shapeopt")
    config = problem.updater.geometry[0]
    part = problem.config_part_node(config)
    part.surfaces[0] = SurfaceNode.create(surface_type)
    item = next(item for item in config["constraints"] if item["type"] == "Fairness")
    editor = UpdaterEditor()
    editor.edit_node(problem.updater, problem)
    form = next(
        form
        for form in editor.findChildren(ParamForm)
        if "max_curvature" in form.controls
    )
    assert set(form.controls) == {"max_curvature"}
    assert set(item["params"]) == {"max_curvature"}
    validation = DefinitionValidation(problem)
    validation.updaters()
    assert id(item) not in validation.errors
    editor.close()
    app.processEvents()


def test_quickstart_registers_one_fairness_for_the_whole_boundary_part():
    problem = ProblemLibrary.create("shapeopt")
    config = problem.updater.geometry[0]
    penalties = [item for item in config["constraints"] if item["type"] == "Fairness"]
    assert len(penalties) == 1
    assert "surface_index" not in penalties[0]["params"]


def test_global_fairness_survives_surface_edits_without_binding_state():
    problem = ProblemLibrary.create("shapeopt")
    config = problem.updater.geometry[0]
    part = problem.config_part_node(config)
    penalty = next(item for item in config["constraints"] if item["type"] == "Fairness")
    penalty["params"]["max_curvature"] = 0.6
    assert problem.move_surface(part.surfaces[1], 1)
    problem.add_surface(SurfaceNode.create("bsp_cylinder"), index=1, part=part)
    problem.remove_surface(part.surfaces[0])
    assert any(item is penalty for item in config["constraints"])
    assert penalty["params"] == {"max_curvature": 0.6}


def test_homogeneous_material_sensitivity_checkbox_reaches_native_task(tmp_path):
    from morphopt.ui.widgets.editor import PropertyEditor
    from PySide6.QtWidgets import QApplication

    app = QApplication.instance() or QApplication([])
    problem = ProblemLibrary.create("shapeopt")
    material = problem.material_nodes()[0]
    editor = PropertyEditor()
    editor.edit_node(material, completion_problem=problem)
    editor._controls["sensitivity"].setChecked(True)
    assert material.sensitivity
    assert checked_round_trip(problem, tmp_path).material_nodes()[0].sensitivity
    editor.close()
    app.processEvents()
