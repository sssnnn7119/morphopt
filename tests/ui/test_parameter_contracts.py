"""Every structured UI field must reach a real backend parameter."""
from __future__ import annotations
from morphopt.ui.model.fields import field_defaults
from morphopt.ui.model.material_models import MATERIAL_MODEL_CHOICES
from morphopt.ui.model.configuration import symmetry_constraint

import ast
import base64
import inspect
import os
from pathlib import Path
from textwrap import dedent
from types import SimpleNamespace

import numpy as np
import pytest
import torch
import torchfea
import torchfea_cad

import morphopt
from morphopt.ui.application import ProblemLibrary, ProblemSession
from morphopt.ui.application.fields import fields_for_node
from morphopt.ui.codegen.generator import (
    _emit_material_init,
    _render_part_constructor,
    _render_updater_item,
    _surface_constraints_for_part,
    render_cad_operation_call,
    render_component_call,
    render_surface_call,
)
from morphopt.ui.i18n import LocalizationManager
from morphopt.ui.model import registry as R
from morphopt.ui.model.problem import (
    CADOperationNode, HelperVariableNode, FEAComponentNode,
    PartNode, SurfaceNode,
)


def literal_call(expression):
    call = ast.parse(expression, mode="eval").body
    assert isinstance(call, ast.Call)
    return (
        [ast.literal_eval(arg) for arg in call.args],
        {keyword.arg: ast.literal_eval(keyword.value) for keyword in call.keywords},
    )


def backend_surface_factory(spec):
    if spec.backend_class == "BREPSurface":
        return morphopt.BoundaryPart.BREPSurface
    if spec.factory is None:
        return morphopt.BoundaryPart.MeshSurface.initialize_from_stl_file
    family, method = spec.factory.split(".")
    return getattr(getattr(morphopt.BoundaryPart, family), method)


@pytest.mark.parametrize("kind,spec", R.SURFACE_TYPES.items())
def test_surface_fields_reach_factory(kind, spec):
    surface = SurfaceNode.create(kind)
    args, kwargs = literal_call(render_surface_call(surface))
    assert "flip" not in kwargs
    assert "flip" not in surface.to_dict()["params"]
    with pytest.raises(ValueError):
        SurfaceNode.create(kind, flip=True)
    bound = inspect.signature(backend_surface_factory(spec)).bind(*args, **kwargs)
    if kind == "brep_surface":
        assert bound.arguments["path_step"] == ""
        assert surface.filename == ""
        assert surface.data == ""
        assert surface.brep_metadata == "{}"
        return
    for field in spec.fields:
        assert bound.arguments[field.key] == surface.get_field(field.key)


@pytest.mark.parametrize("kind", ["bsp_cylinder", "cpgeo_cylinder", "cpgeo_sphere"])
def test_surface_factories_construct_with_ui_parameters(kind):
    spec = R.SURFACE_TYPES[kind]
    params = field_defaults(spec.fields)
    params.update(r0=2.0, seed_size=1.5, init_location=[1.0, 2.0, 3.0])
    if kind.endswith("cylinder"):
        params.update(length=12.0)
    with pytest.raises(TypeError):
        backend_surface_factory(spec)(**params, flip=True)
    surface = backend_surface_factory(spec)(**params)
    assert surface.is_updatable is True
    assert not any(hasattr(surface, key) for key in ("MaxC", "MaxR", "MaxFF", "barrier_function"))
    assert surface.init_size == 1.5
    assert surface.flip is False
    assert surface.control_points.shape[1] == 3
    assert np.isfinite(surface.control_points.cpu().numpy()).all()
    assert not any(field.key in {"maxC", "maxR", "maxFF", "MaxC"} for field in spec.fields)


@pytest.mark.parametrize("kind,spec", R.PART_TYPES.items())
def test_part_fields_reach_constructor_or_explicit_base_parameter(kind, spec, tmp_path):
    part = PartNode.create(kind, name="body")
    # Empty import paths are deliberate unfinished definitions, so use actual
    # values to check every field rather than have codegen omit optional ones.
    for field in spec.fields:
        if part.get_field(field.key) == "":
            part.set_field(field.key, "selected")
    rendered = _render_part_constructor(
        part, asset_paths={id(part): "morphopt_assets/selected.inp"}
    )
    kwargs = eval(rendered, {
        "self": SimpleNamespace(**{kind: lambda **values: values}),
        "os": os, "__file__": str(tmp_path / "model.py"),
    })
    cls = getattr(morphopt, kind)
    inspect.signature(cls).bind(**kwargs)
    declared = {
        name for base in cls.__mro__ for name, parameter
        in inspect.signature(base.__init__).parameters.items()
        if parameter.kind not in (parameter.VAR_KEYWORD, parameter.VAR_POSITIONAL)
    }
    for field in spec.fields:
        key = field.key
        assert key in declared, (kind, key)
        expected = (
            str(tmp_path / "morphopt_assets" / "selected.inp")
            if key == "mesh_file" else part.get_field(key)
        )
        if key == "mesh_file":
            assert Path(kwargs[key]) == Path(expected)
        else:
            assert kwargs[key] == expected


@pytest.mark.parametrize("kind,spec", R.LOAD_TYPES.items())
def test_load_fields_and_amplitude_counts_match_backend(kind, spec):
    component = FEAComponentNode.create(kind)
    for field in spec.fields:
        if field.type == "combo" and component.get_field(field.key) in (None, ""):
            component.set_field(field.key, "selected")
    args, kwargs = literal_call(render_component_call(component))
    cls = getattr(morphopt.FEAParams, spec.backend_class)
    inspect.signature(cls).bind(*args, **kwargs)
    assert set(kwargs) == {field.key for field in spec.fields}
    assert kwargs == {field.key: component.get_field(field.key) for field in spec.fields}
    assert cls(*args, **kwargs).num_values == spec.num_values


@pytest.mark.parametrize("kind", next(
    field.choices for field in R.LOAD_TYPES["PenaltyDoF"].fields
    if field.key == "obj_type"
))
def test_penalty_object_type_choices_are_supported_by_assembly(kind):
    assembly = torchfea.assembly.AssemblyDefinition()
    component = morphopt.FEAParams.PenaltyDoF("selected", 0, obj_type=kind)
    component.modify_fea(torchfea.FEAController(assembly), "penalty")
    assert assembly.get_load("penalty") == torchfea.loads.PenaltyDofDefinition("selected", 0, kind)


@pytest.mark.parametrize("kind,spec", R.CAD_OPERATION_TYPES.items())
def test_cad_fields_reach_native_operation(kind, spec, tmp_path):
    from morphopt.ui.application.cad import cad_operation_from_node

    operation = CADOperationNode.create(kind, operation_id="feature")
    for field in spec.fields:
        if field.type in {"combo", "str"}:
            operation.set_field(field.key, f"selected_{field.key}")
    if kind == "StepImport":
        content = b"STEP payload"
        operation.data = base64.b64encode(content).decode("ascii")
        relative = "morphopt_assets/" + operation.filename
        asset = tmp_path / relative
        asset.parent.mkdir()
        asset.write_bytes(content)
        rendered = render_cad_operation_call(operation, asset_paths={id(operation): relative})
        exported = eval(rendered, {
            "torchfea_cad": torchfea_cad, "os": os, "__file__": str(tmp_path / "model.py"),
        })
        preview = cad_operation_from_node(operation)
        assert (exported.id, exported.filename, exported.data) == (
            preview.id, preview.filename, preview.data,
        )
        return
    rendered = render_cad_operation_call(operation)
    args, kwargs = literal_call(rendered)
    cls = getattr(torchfea_cad, kind)
    bound = inspect.signature(cls).bind(*args, **kwargs)
    assert bound.arguments["id"] == "feature"
    for field in spec.fields:
        assert bound.arguments[field.key] == operation.get_field(field.key)
    # Preview and exported scripts must construct the same native CAD data.
    preview = cad_operation_from_node(operation)
    exported = cls(*args, **kwargs)
    for key in bound.arguments:
        assert getattr(preview, key) == getattr(exported, key)


UPDATER_ITEMS = [
    (category, kind, spec)
    for category, catalog in R.UPDATER_CATALOG.items()
    for kind, spec in catalog.items()
]


@pytest.mark.parametrize("category,kind,spec", UPDATER_ITEMS)
def test_updater_term_fields_reach_backend(category, kind, spec):
    params = field_defaults(spec.fields)
    if kind == "VolFrac":
        params["elementname"] = "C3D8"
    expression = _render_updater_item({"type": kind, "params": params}, category)
    root = (morphopt.UpdaterBoundaryPart if spec.group == "geometry"
            else morphopt.UpdaterSIMPMaterial)
    target = eval(expression.split("(", 1)[0], {"self": root, "morphopt": morphopt})
    args, kwargs = literal_call(expression)
    inspect.signature(target).bind(*args, **kwargs)
    assert kwargs == params


@pytest.mark.parametrize("kind,group", [("QuadraticShapeDerivative", "geometry"), ("QuadraticSensitivity", "materials")])
def test_quadratic_surrogate_ui_edit_and_codegen(kind, group, tmp_path):
    from PySide6.QtWidgets import QApplication

    from morphopt.ui.widgets.param_form import ParamForm
    from morphopt.ui.application.updaters import updater_item

    app = QApplication.instance() or QApplication([])
    item = updater_item(kind, "objectives")
    spec = R.UPDATER_CATALOG["objectives"][kind]
    form = ParamForm(item["params"], spec.fields)
    memory = form.controls["memory_size"]
    memory.setText("4")
    memory.editingFinished.emit()
    app.processEvents()
    assert item["params"]["memory_size"] == 4
    expression = _render_updater_item(item, "objectives")
    root = morphopt.UpdaterBoundaryPart if group == "geometry" else morphopt.UpdaterSIMPMaterial
    objective = eval(expression, {"self": root})
    assert objective.history.memory_size == 4
    if group == "geometry":
        problem = ProblemLibrary.create("shapeopt")
        problem.updater.geometry[0]["objective_functions"] = [item]
        saved = ProblemLibrary.save(problem, tmp_path / "quadratic.morph")
        loaded = ProblemLibrary.load(saved)
        assert loaded.updater.geometry[0]["objective_functions"][0] == item
        from morphopt.ui.codegen.generator import generate_base_source

        source = generate_base_source(loaded)
        assert expression in source
        compile(source, "quadratic.py", "exec")
    form.close()


@pytest.mark.parametrize("kind,parameters", [
    ("ShapeDerivative", {}),
    ("QuadraticShapeDerivative", {"memory_size": 10}),
    ("Sensitivity", {}),
    ("QuadraticSensitivity", {"memory_size": 10}),
])
def test_physical_objective_ui_has_no_sensitivity_scaling(kind, parameters):
    from morphopt.ui.application.updaters import updater_item

    item = updater_item(kind, "objectives")
    assert item["params"] == parameters
    spec = R.UPDATER_CATALOG["objectives"][kind]
    assert {field.key for field in spec.fields} == set(parameters)
    expression = _render_updater_item(item, "objectives")
    root = morphopt.UpdaterBoundaryPart if spec.group == "geometry" else morphopt.UpdaterSIMPMaterial
    objective = eval(expression, {"self": root})
    assert not hasattr(objective, "normalize_gradient")
    assert not hasattr(objective, "factor")


@pytest.mark.parametrize("kind,spec", [
    (kind, spec) for kind, spec in R.SURFACE_SYMMETRY_CONSTRAINTS.items()
    if spec.factory is not None
])
def test_symmetry_fields_reach_surface_owned_constraint(kind, spec):
    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    surface_kind = "bsp_cylinder" if spec.factory == "BSP" else "cpgeo_cylinder"
    part.surfaces.clear()
    for index in range(2):
        part.add_surface(SurfaceNode.create(surface_kind))
    item = symmetry_constraint(kind)
    item["surface_index"] = 0
    if spec.related_surface:
        item["related_surface_index"] = 1
    statements, body, symmetries = _surface_constraints_for_part(
        {"symmetry_constraints": [item]}, part, problem,
    )
    assert not body
    if symmetries:
        call = ast.parse(symmetries[0][0], mode="eval").body
        assert not statements
    else:
        call = ast.parse(statements[0], mode="eval").body.args[0]
    kwargs = {kw.arg: ast.literal_eval(kw.value) for kw in call.keywords}
    surface_cls = getattr(morphopt.BoundaryPart, spec.factory)
    constraint_cls = getattr(surface_cls, spec.method)
    args = [object()] if spec.related_surface else []
    inspect.signature(constraint_cls).bind(*args, **kwargs)
    assert kwargs == field_defaults(spec.fields)


@pytest.mark.parametrize("order", [3, 5, "PERIODS"])
def test_bsp_rotation_round_trip_and_generated_surface_constraint(tmp_path, order):
    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    part.surfaces.clear()
    part.add_surface(SurfaceNode.create(
        "bsp_cylinder", r0=2.0, length=4.0, seed_size=1.0,
    ))
    if isinstance(order, str):
        problem.helper_variables.append(HelperVariableNode(name=order, params={"value": "5"}))
    item = symmetry_constraint("BspRotation", order=order)
    item["surface_index"] = 0
    problem.updater.geometry[0]["symmetry_constraints"] = [item]
    assert "BspRotation" in R.available_surface_symmetry_types(["bsp_cylinder"])
    assert "BspRotation" not in R.available_surface_symmetry_types(["cpgeo_cylinder"])
    visible_fields = {field.key for field in fields_for_node(part.surfaces[0], problem)[0]}
    assert not visible_fields & {"num_U_ratio", "num_V_ratio"}

    path = ProblemLibrary.save(problem, tmp_path / "rotation.morph")
    loaded = ProblemLibrary.load(path)
    assert loaded.updater.geometry[0]["symmetry_constraints"] == [item]
    source = ProblemSession(loaded).source()
    assert f"surface_0.add_constraint(surface_0.rotate(order={order}))" in source
    assert f"num_U_ratio={order}" in source
    namespace = {"__name__": "test_bsp_rotation"}
    exec(source, namespace)
    geometry = namespace["ThisController"].Params.GeometryParams()
    geometry.initialize()
    boundary = next(iter(geometry.interfaces.values()))
    surface = boundary.surface_interface(0)
    expected_order = 5 if isinstance(order, str) else order
    assert surface.constraints[0].order == expected_order
    assert surface.model.size[1] % expected_order == 0
    assert isinstance(surface.constraints[0], surface.rotate)


def test_bsp_rotation_alignment_tracks_order_edits_and_removal():
    problem = ProblemLibrary.create("shapeopt")
    surface = problem.parts()[0].surfaces[0]
    item = symmetry_constraint("BspRotation", order=5)
    item["surface_index"] = 0
    constraints = problem.updater.geometry[0]["symmetry_constraints"] = [item]
    assert literal_call(render_surface_call(surface, problem))[1]["num_U_ratio"] == 5
    item["params"]["order"] = 7
    assert literal_call(render_surface_call(surface, problem))[1]["num_U_ratio"] == 7
    constraints.clear()
    assert literal_call(render_surface_call(surface, problem))[1]["num_U_ratio"] == 1
    assert surface.num_U_ratio == 1


def test_bsp_rotation_alignment_combines_orders_and_helper_constants():
    import math

    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    surface = part.surfaces[0]
    surface.r0, surface.length = 2.0, 4.0
    problem.helper_variables.append(HelperVariableNode(name="PERIODS", params={"value": "5"}))
    items = [symmetry_constraint("BspRotation", order=order) for order in ("PERIODS", 3)]
    for item in items:
        item["surface_index"] = 0
    problem.updater.geometry[0]["symmetry_constraints"] = items
    expression = render_surface_call(surface, problem)
    assert "num_U_ratio=math.lcm(PERIODS, 3)" in expression
    kernel_surface = eval(expression, {"self": morphopt.BoundaryPart, "math": math, "PERIODS": 5})
    assert kernel_surface.model.size[1] % 15 == 0


@pytest.mark.parametrize("kind,method,params", [
    ("BspZMirror", "mirror_z", {}),
    ("BspZAntisymmetry", "antisymmetry_z", {}),
    ("BspZPeriodic", "periodic_z", {"periods": 3}),
    ("BspZPeriodic", "periodic_z", {"periods": "PERIODS"}),
])
def test_bsp_axial_constraints_round_trip_and_generate_valid_geometry(tmp_path, kind, method, params):
    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    part.surfaces.clear()
    part.add_surface(SurfaceNode.create("bsp_cylinder", r0=2.0, length=30.0, seed_size=1.0))
    problem.helper_variables.append(HelperVariableNode(name="PERIODS", params={"value": "3"}))
    item = symmetry_constraint(kind, **params)
    item["surface_index"] = 0
    problem.updater.geometry[0]["symmetry_constraints"] = [item]
    assert kind in R.available_surface_symmetry_types(["bsp_cylinder"])
    assert kind not in R.available_surface_symmetry_types(["cpgeo_cylinder"])
    path = ProblemLibrary.save(problem, tmp_path / "axial.morph")
    loaded = ProblemLibrary.load(path)
    assert loaded.updater.geometry[0]["symmetry_constraints"] == [item]
    source = ProblemSession(loaded).source()
    kwargs = ", ".join(f"{key}={value}" for key, value in params.items())
    assert f"surface_0.add_constraint(surface_0.{method}({kwargs}))" in source
    if kind == "BspZPeriodic":
        assert f"num_V_ratio={params['periods']}" in source
    namespace = {"__name__": "test_bsp_axial"}
    exec(source, namespace)
    geometry = namespace["ThisController"].Params.GeometryParams()
    geometry.initialize()
    surface = next(iter(geometry.interfaces.values())).surface_interface(0)
    assert type(surface.constraints[0]).__name__ == R.SURFACE_SYMMETRY_CONSTRAINTS[kind].backend_class
    if kind == "BspZPeriodic":
        assert surface.constraints[0].periods == 3
        assert surface.constraints[0].period_length > 0


def test_bsp_axial_alignment_is_independent_of_circumferential_rotation():
    problem = ProblemLibrary.create("shapeopt")
    surface = problem.parts()[0].surfaces[0]
    rotation = symmetry_constraint("BspRotation", order=3)
    periodic = symmetry_constraint("BspZPeriodic", periods=5)
    for item in (rotation, periodic):
        item["surface_index"] = 0
    items = problem.updater.geometry[0]["symmetry_constraints"] = [rotation, periodic]
    parameters = literal_call(render_surface_call(surface, problem))[1]
    assert (parameters["num_U_ratio"], parameters["num_V_ratio"]) == (3, 5)
    periodic["params"]["periods"] = 7
    assert literal_call(render_surface_call(surface, problem))[1]["num_V_ratio"] == 7
    items.remove(periodic)
    parameters = literal_call(render_surface_call(surface, problem))[1]
    assert (parameters["num_U_ratio"], parameters["num_V_ratio"]) == (3, 1)
    assert surface.num_V_ratio == 1


@pytest.mark.parametrize("material_type", R.MATERIAL_TYPES)
@pytest.mark.parametrize("model", MATERIAL_MODEL_CHOICES)
def test_every_visible_material_field_reaches_its_constructor(material_type, model):
    problem = ProblemLibrary.create("simp")
    original = problem.material_nodes()[0]
    material = R.MATERIAL_TYPES[material_type](name=original.name)
    material.set_part(original.part)
    problem.materials.assignments[0] = material
    material.material_model = model
    visible, _, _ = fields_for_node(material, problem)
    visible_keys = {field.key for field in visible}
    if material_type == "SIMP_BSPFieldMaterials":
        assert {"bounding_box", "simp_field_resolution", "degree", "initial_ratio",
                "simp_ratio_min", "voidpenalfactor", "materialpenalty"} <= visible_keys
        if model in ("NeoHookean", "NeoHookeanLnJ"):
            assert {"mumax", "kappamax"} <= visible_keys
            assert not {"mu", "kappa"} & visible_keys
    lines = []
    _emit_material_init(lines.append, problem)
    tree = ast.parse(dedent("\n".join(lines)))
    ctor = next(call for call in ast.walk(tree) if isinstance(call, ast.Call)
                and ast.unparse(call.func) == f"morphopt.{material_type}")
    kwargs = {kw.arg: kw.value for kw in ctor.keywords}
    parameter_call = kwargs.pop("material_parameters")
    assert ast.unparse(parameter_call.func) == f"self.models.{model}Params"
    material_parameters = {kw.arg: ast.literal_eval(kw.value) for kw in parameter_call.keywords}
    constructor_params = {key: ast.literal_eval(value) for key, value in kwargs.items()}
    typed = getattr(morphopt.MaterialsParams.models, f"{model}Params")
    parameter_values = typed(**material_parameters)
    inspect.signature(getattr(morphopt, material_type)).bind(
        **constructor_params, material_parameters=parameter_values,
    )
    for field in visible:
        key = field.key
        if key != "material_model":
            actual = constructor_params[key] if key in constructor_params else material_parameters[key]
            assert actual == material.get_field(key), (material_type, model, key)
    if material_type == "SIMP_BSPFieldMaterials" and model in ("NeoHookean", "NeoHookeanLnJ"):
        assert material_parameters == {"mu": material.mumax, "kappa": material.kappamax}


@pytest.mark.parametrize("devices", [["cpu"] * 3, ["cpu", "cuda:1", "cpu"]])
def test_solver_device_selection_and_task_groups_reach_backend(devices):
    problem = ProblemLibrary.create("shapeopt")
    problem.solver.num_process = 3
    problem.solver.process_devices = devices
    first = next(iter(problem.steps.step_values))
    for name in ("second", "third"):
        problem.steps.step_values[name] = dict(problem.steps.step_values[first])
    groups = [["second", first], ["third"]]
    problem.solver.task_step_list = groups
    namespace = {"__name__": "parameter_contract"}
    exec(ProblemSession(problem).source(), namespace)
    solver = namespace["ThisController"].Solver(None)
    assert solver.process_devices == devices
    assert solver.num_process == 3
    assert solver.task_step_list == groups


def test_fairness_helper_variable_is_emitted_as_an_expression():
    problem = ProblemLibrary.create("shapeopt")
    problem.helper_variables.append(HelperVariableNode(name="curvature_limit", params={"value": "0.25"}))
    item = {"type": "Fairness", "params": {"max_curvature": "curvature_limit"}}
    call = ast.parse(_render_updater_item(item, "constraints", problem), mode="eval").body
    value = next(keyword.value for keyword in call.keywords if keyword.arg == "max_curvature")
    assert isinstance(value, ast.Name) and value.id == "curvature_limit"


def test_parameter_form_shows_code_field_and_fairness_help():
    from PySide6.QtWidgets import QApplication, QLabel
    from morphopt.ui.widgets.param_form import ParamForm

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
        for catalog in (R.SURFACE_TYPES, R.PART_TYPES, R.LOAD_TYPES,
                        R.MATERIAL_TYPES, R.CAD_OPERATION_TYPES,
                        R.SURFACE_SYMMETRY_CONSTRAINTS, R.UPDATER_OBJECTIVES, R.UPDATER_CONSTRAINTS):
            for spec in catalog.values():
                assert spec.label_key in table
                for field in spec.fields:
                    assert field.label_key in table
                    if field.doc_key:
                        assert field.doc_key in table
        for key in ("max_curvature",):
            field = next(f for f in R.UPDATER_CONSTRAINTS["Fairness"].fields if f.key == key)
            assert "Fairness" in table[field.doc_key]
        assert not any("每次迭代允许的最大" in value for key, value in table.items()
                       if key.startswith("ui.schema.fields.max"))


def test_global_fairness_limit_round_trip_through_ui_and_script(tmp_path):
    from PySide6.QtWidgets import QApplication
    from morphopt.ui.widgets.param_form import ParamForm
    from morphopt.ui.widgets.updater_editor import UpdaterEditor

    app = QApplication.instance() or QApplication([])
    problem = ProblemLibrary.create("shapeopt")
    editor = UpdaterEditor()
    editor.edit_node(problem.updater, problem)
    form = next(form for form in editor.findChildren(ParamForm) if "max_curvature" in form.controls)
    assert set(form.controls) == {"max_curvature"}
    limit = form.controls["max_curvature"]
    limit.setText("0.6")
    limit.editingFinished.emit()
    loaded = ProblemLibrary.load(ProblemLibrary.save(problem, tmp_path / "fairness.morph"))
    namespace = {"__name__": "fairness_ui_test"}
    exec(ProblemSession(loaded).source(), namespace)
    updater = namespace["ThisController"].Updater.UpdaterBoundaryPart()
    updater.define_objective()
    fairness = next(item for item in updater.constraints_funcs.values() if isinstance(item, morphopt.shapeopt.objectivefuncs.Fairness))
    assert not hasattr(fairness, "surface_index")
    assert fairness.max_curvature == 0.6
    from morphopt.ui.application.validation import DefinitionValidation
    validation = DefinitionValidation(loaded)
    validation.updaters()
    config = loaded.updater.geometry[0]
    item = next(item for item in config["constraints"] if item["type"] == "Fairness")
    assert id(item) not in validation.errors
    editor.close()
    app.processEvents()


@pytest.mark.parametrize("parameters", [{"max_curvature": 0}, {"max_curvature": -1}])
def test_invalid_fairness_definition_is_marked_in_the_model_tree(parameters):
    from morphopt.ui.application.validation import DefinitionValidation
    problem = ProblemLibrary.create("shapeopt")
    item = next(item for item in problem.updater.geometry[0]["constraints"] if item["type"] == "Fairness")
    item["params"].update(parameters)
    validation = DefinitionValidation(problem)
    validation.updaters()
    assert id(item) in validation.errors


@pytest.mark.parametrize("surface_type,factor", [("bsp_cylinder", 1), ("cpgeo_cylinder", 1), ("cpgeo_sphere", 2)])
@pytest.mark.parametrize("limit_ratio,invalid", [(0.9, True), (1.0, False), (1.1, False)])
def test_fairness_checks_initial_analytic_curvature(surface_type, factor, limit_ratio, invalid):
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


@pytest.mark.parametrize("surface_type", ["bsp_cylinder", "cpgeo_cylinder", "cpgeo_sphere"])
@pytest.mark.parametrize("use_constant", [False, True])
def test_zero_surface_radius_is_invalid_without_fairness(surface_type, use_constant):
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    problem.updater.geometry[0]["constraints"] = []
    problem.helper_variables.append(HelperVariableNode(name="radius", params={"value": "0.0"}))
    surface = SurfaceNode.create(surface_type, r0="radius" if use_constant else 0.0)
    validation = DefinitionValidation(problem)
    validation.node(surface)
    assert id(surface) in validation.errors
    assert len(validation.errors[id(surface)]) == 1


@pytest.mark.parametrize("setting", ["fixed", "unknown_wavelength", "custom", "expression"])
def test_initial_curvature_does_not_guess_unknown_or_unconstrained_geometry(setting):
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    surface = SurfaceNode.create("bsp_cylinder", r0=2.0, perturbation_L=-1.0)
    if setting == "fixed":
        surface.is_updatable = False
    elif setting == "unknown_wavelength":
        surface.perturbation_L = "compute_wavelength()"
    elif setting == "custom":
        surface.custom_class = "CustomSurface"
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
def test_initial_curvature_checks_the_perturbed_cylinder_crest(surface_type, wavelength, limit_ratio, invalid):
    from morphopt.constants import CONSTANT
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    radius = 2.0
    surface = SurfaceNode.create(surface_type, r0=radius, perturbation_L=wavelength)
    part.surfaces = [surface]
    ratio = CONSTANT.KERNEL.SURFACE.CYLINDER_INITIAL_PERTURBATION_RATIO
    estimate = (radius * (1 + ratio))**-2 + (radius * ratio * (2 * np.pi / wavelength)**2)**2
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


def test_initial_curvature_resolves_literal_radius_and_limit_constants():
    from morphopt.ui.application.validation import DefinitionValidation

    problem = ProblemLibrary.create("shapeopt")
    part = problem.parts()[0]
    surface = SurfaceNode.create("cpgeo_sphere", r0="radius")
    part.surfaces = [surface]
    problem.helper_variables.extend([
        HelperVariableNode(name="radius", params={"value": "2.0"}),
        HelperVariableNode(name="curvature_limit", params={"value": "0.4"}),
    ])
    config = problem.updater.geometry[0]
    config["symmetry_constraints"] = []
    item = {"type": "Fairness", "params": {"max_curvature": "curvature_limit"}}
    config["constraints"] = [item]
    validation = DefinitionValidation(problem)
    validation.updaters()
    assert id(item) in validation.errors
    assert id(surface) in validation.errors


@pytest.mark.parametrize("surface_type", ["bsp_cylinder", "cpgeo_cylinder"])
def test_fairness_uses_identical_curvature_only_fields_and_source(surface_type):
    from PySide6.QtWidgets import QApplication
    from morphopt.ui.widgets.param_form import ParamForm
    from morphopt.ui.widgets.updater_editor import UpdaterEditor
    from morphopt.ui.application.validation import DefinitionValidation

    app = QApplication.instance() or QApplication([])
    problem = ProblemLibrary.create("shapeopt")
    config = problem.updater.geometry[0]
    part = problem.config_part_node(config)
    part.surfaces[0] = SurfaceNode.create(surface_type)
    item = next(item for item in config["constraints"] if item["type"] == "Fairness")
    editor = UpdaterEditor()
    editor.edit_node(problem.updater, problem)
    form = next(form for form in editor.findChildren(ParamForm) if "max_curvature" in form.controls)
    assert set(form.controls) == {"max_curvature"}
    call = ast.parse(_render_updater_item(item, "constraints", problem), mode="eval").body
    assert call.func.attr == "Fairness"
    assert {keyword.arg for keyword in call.keywords} == {"max_curvature"}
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
