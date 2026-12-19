"""JSON persistence with schema projection at the file import boundary.

Supported content is retained, omissions use current defaults, and discarded
content is reported. Internal model hydration remains strict.
"""

from __future__ import annotations

import base64
import json
import logging
import os
from collections.abc import Callable
from copy import deepcopy
from pathlib import Path

from ...constants import CONSTANT
from ..i18n import LocalizedMessage, localized_message
from .configuration import (
    geometry_updater_config,
    materials_updater_config,
    metric_term_config,
    objective_term_config,
)
from .fields import field_defaults
from .problem import Node, ProblemDefinition, ProblemNode
from .registry import (
    NODE_FAMILIES,
    NODE_TYPES,
    SURFACE_SYMMETRY_CONSTRAINTS,
    UPDATER_CONSTRAINTS,
    UPDATER_OBJECTIVES,
    resolve_node_type,
)
from .strategies import strategy_specs

MORPH_SUFFIX = ".morph"


def asset_references(document: dict):
    """Yield mutable file references for native tasks, including objective scripts."""

    def visit(node):
        if not isinstance(node, dict):
            return
        params = node.get("params")
        if isinstance(params, dict):
            for key in ("mesh_file", "path_stl", "file"):
                if params.get(key):
                    yield params, key
            if node.get("kind") == "objective":
                for variable in (
                    params.get("objective_function", {}).get("variables", {}).values()
                ):
                    if variable.get("file"):
                        yield variable, "file"
        for child in node.get("children", []):
            yield from visit(child)

    yield from visit(document.get("root"))


def save_morph(problem: ProblemDefinition, path: str | Path) -> str:
    """Write ``problem`` to a ``*.morph`` file (appends suffix if missing).

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        path (str | Path): Filesystem path read, restored, or written by this operation.

    Returns:
        str: Write ``problem`` to a ``*.morph`` file (appends suffix if missing).
    """
    path = str(path)
    if not path.endswith(MORPH_SUFFIX):
        path += MORPH_SUFFIX
    document = problem.to_dict()
    base = Path(path).resolve().parent
    for params, key in asset_references(document):
        reference = Path(params[key]).expanduser()
        if reference.is_absolute():
            try:
                params[key] = Path(os.path.relpath(reference, base)).as_posix()
            except ValueError:
                # Windows cannot express a relative path across drives or UNC shares.
                params[key] = reference.as_posix()
    Path(path).write_text(
        json.dumps(document, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )
    return path


def load_morph(
    path: str | Path, *, issues: list[LocalizedMessage] | None = None
) -> ProblemDefinition:
    """Read supported fields, default omissions and report discarded content.

    Args:
        path (str | Path): Filesystem path read, restored, or written by this operation.
        issues (list[LocalizedMessage] | None): Optional list receiving recoverable import or
            validation messages.

    Returns:
        ProblemDefinition: Read supported fields, default omissions and report discarded
            content.
    """
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise ValueError(localized_message("ui.import.invalid_document"))
    directory = Path(path).resolve().parent
    for params, key in asset_references(data):
        reference = (directory / Path(params[key]).expanduser()).resolve()
        if params.get("operation_type") == "StepImport":
            params.setdefault("filename", reference.name)
            params["data"] = base64.b64encode(reference.read_bytes()).decode("ascii")
            del params[key]
        else:
            params[key] = str(reference)
    reader = _DefinitionReader()
    problem = reader.read(data)
    if issues is not None:
        issues.extend(reader.issues)
    else:
        for issue in reader.issues:
            logging.getLogger(__name__).warning("%s", issue)
    return problem


class _DefinitionReader:
    """Project a file onto the current schema without weakening model constructors."""

    def __init__(self) -> None:
        """Initialize _DefinitionReader and its configuration state."""
        self.issues: list[LocalizedMessage] = []

    def note(self, key: str, path: str, **values: object) -> None:
        """Return note.

        Args:
            key (str): Lookup key identifying the requested field or registered item.
            path (str): Filesystem path read, restored, or written by this operation.
            **values: Additional keyword arguments accepted by the shared interface.
        """
        self.issues.append(localized_message(f"ui.import.{key}", path=path, **values))

    def mapping(
        self, value: object, defaults: dict, path: str, optional: tuple[str, ...] = ()
    ) -> dict:
        """Return mapping.

        Args:
            value (object): Value assigned to or evaluated for the selected field.
            defaults (dict): Default configuration values used when a field is absent.
            path (str): Filesystem path read, restored, or written by this operation.
            optional (tuple[str, ...]): Additional accepted mapping keys beyond the declared
                defaults.

        Returns:
            dict: Mapping.
        """
        if not isinstance(value, dict):
            self.note(
                "skipped", path, reason=localized_message("ui.import.expected_object")
            )
            return deepcopy(defaults)
        unknown = value.keys() - defaults.keys() - set(optional)
        missing = defaults.keys() - value.keys()
        if unknown:
            self.note("ignored_fields", path, fields=", ".join(sorted(unknown)))
        if missing and not path.endswith(".params"):
            self.note("default_fields", path, fields=", ".join(sorted(missing)))
        return {
            **deepcopy(defaults),
            **{
                key: item
                for key, item in value.items()
                if key in defaults or key in optional
            },
        }

    def sequence(self, value: object, path: str) -> list:
        """Return sequence.

        Args:
            value (object): Value assigned to or evaluated for the selected field.
            path (str): Filesystem path read, restored, or written by this operation.

        Returns:
            list: Sequence.
        """
        if isinstance(value, list):
            return value
        self.note("skipped", path, reason=localized_message("ui.import.expected_list"))
        return []

    def node(self, value: object, path: str) -> Node | None:
        """Return node.

        Args:
            value (object): Value assigned to or evaluated for the selected field.
            path (str): Filesystem path read, restored, or written by this operation.

        Returns:
            Node | None: Node.
        """
        if (
            not isinstance(value, dict)
            or not isinstance(value.get("kind"), str)
            or value["kind"] not in NODE_TYPES
        ):
            self.note(
                "skipped",
                path,
                reason=str(
                    value.get("kind")
                    if isinstance(value, dict)
                    else type(value).__name__
                ),
            )
            return None
        kind = value["kind"]
        raw = value.get("params", {})
        if not isinstance(raw, dict):
            self.note(
                "skipped",
                f"{path}.params",
                reason=localized_message("ui.import.expected_object"),
            )
            raw = {}
        base = NODE_TYPES[kind]
        if kind in NODE_FAMILIES and base.type_field not in raw:
            default_type = next(iter(NODE_FAMILIES[kind]))
            self.note(
                "default_fields", path, fields=f"{base.type_field}={default_type}"
            )
            raw = {**raw, base.type_field: default_type}
        try:
            node_type = resolve_node_type(kind, raw)
        except (TypeError, ValueError) as error:
            self.note("skipped", path, reason=str(error))
            return None
        defaults = node_type().to_dict()["params"]
        if kind == "objective" and "objective_function" in raw:
            defaults = {"objective_function": {}}
        params = self.mapping(raw, defaults, f"{path}.params")
        if kind == "updater":
            for group, factory in (
                ("geometry", geometry_updater_config),
                ("materials", materials_updater_config),
            ):
                configs = self.sequence(params[group], f"{path}.{group}")
                params[group] = [
                    self.updater(config, factory(), group, f"{path}.{group}[{index}]")
                    for index, config in enumerate(configs)
                ]
        elif kind == "objective" and "objective_function" not in params:
            for field, factory, default_type in (
                (
                    "objective_terms",
                    objective_term_config,
                    CONSTANT.UI.OBJECTIVE.DEFAULT_TYPE,
                ),
                ("metrics_terms", metric_term_config, CONSTANT.UI.METRIC.DEFAULT_TYPE),
            ):
                params[field] = self.terms(
                    params[field], factory, f"{path}.{field}", default_type
                )
        node_data = self.mapping(
            value, {"kind": kind, "name": "", "params": {}, "children": []}, path
        )
        try:
            node = node_type(name=node_data["name"], params=params, children=[])
        except (TypeError, ValueError) as error:
            self.note("skipped", path, reason=str(error))
            return None
        for index, child in enumerate(
            self.sequence(node_data["children"], f"{path}.children")
        ):
            child_path = f"{path}.children[{index}]"
            restored = self.node(child, child_path)
            if restored is not None:
                try:
                    node.add_child(restored)
                except (TypeError, ValueError) as error:
                    self.note("skipped", child_path, reason=str(error))
        return node

    def terms(
        self,
        value: object,
        factory: Callable[[str], dict],
        path: str,
        default_type: str,
    ) -> list[dict]:
        """Return terms.

        Args:
            value (object): Value assigned to or evaluated for the selected field.
            factory (Callable[[str], dict]): Callable constructing the registered model or UI
                component.
            path (str): Filesystem path read, restored, or written by this operation.
            default_type (str): Registered type used when an imported declaration omits its type
                field.

        Returns:
            list[dict]: Terms.
        """
        terms = []
        for index, term in enumerate(self.sequence(value, path)):
            item_path = f"{path}[{index}]"
            try:
                defaults = factory(term.get("type", default_type))
            except (AttributeError, KeyError, TypeError, ValueError) as error:
                self.note("skipped", item_path, reason=str(error))
                continue
            restored = self.mapping(
                term, defaults, item_path, ("name", "id", "case_signature")
            )
            if restored.get("type") == "workspace":
                restored["inputs"] = [
                    self.mapping(
                        item,
                        {"parameters": [], "upper": 0.0},
                        f"{item_path}.inputs[{i}]",
                    )
                    for i, item in enumerate(
                        self.sequence(restored["inputs"], f"{item_path}.inputs")
                    )
                ]
            terms.append(restored)
        return terms

    def updater(self, value: object, defaults: dict, group: str, path: str) -> dict:
        """Return updater.

        Args:
            value (object): Value assigned to or evaluated for the selected field.
            defaults (dict): Default configuration values used when a field is absent.
            group (str): Named group containing the related interfaces or task configuration.
            path (str): Filesystem path read, restored, or written by this operation.

        Returns:
            dict: Updater.
        """
        config = self.mapping(value, defaults, path)
        categories = [
            ("objective_functions", UPDATER_OBJECTIVES),
            ("constraints", UPDATER_CONSTRAINTS),
        ]
        if group == "geometry":
            categories.append(("symmetry_constraints", SURFACE_SYMMETRY_CONSTRAINTS))
        for field, catalog in categories:
            items = []
            for index, item in enumerate(
                self.sequence(config[field], f"{path}.{field}")
            ):
                item_path = f"{path}.{field}[{index}]"
                if not isinstance(item, dict):
                    self.note(
                        "skipped",
                        item_path,
                        reason=localized_message("ui.import.expected_object"),
                    )
                    continue
                default_items = defaults[field]
                default_type = (
                    default_items[0]["type"] if default_items else next(iter(catalog))
                )
                name = item.get("type", default_type)
                if not isinstance(name, str):
                    self.note("skipped", item_path, reason=str(name))
                    continue
                if name in catalog:
                    item_defaults = {
                        "type": name,
                        "params": catalog[name].default_parameters(),
                    }
                else:
                    self.note("skipped", item_path, reason=str(name))
                    continue
                if field == "symmetry_constraints":
                    item_defaults["surface_index"] = None
                    if catalog[name].related_surface:
                        item_defaults["related_surface_index"] = None
                restored = self.mapping(item, item_defaults, item_path)
                restored["params"] = self.mapping(
                    restored["params"], item_defaults["params"], f"{item_path}.params"
                )
                items.append(restored)
            config[field] = items
        raw = config["update_strategy"]
        name = raw.get("type") if isinstance(raw, dict) else None
        spec = strategy_specs(group).get(name) if isinstance(name, str) else None
        strategy_path = f"{path}.update_strategy"
        if spec is None:
            self.note("skipped", strategy_path, reason=str(name))
            config["update_strategy"] = deepcopy(defaults["update_strategy"])
        else:
            policy_defaults = {"type": spec.name, "params": field_defaults(spec.fields)}
            policy = self.mapping(raw, policy_defaults, strategy_path)
            policy["params"] = self.mapping(
                policy["params"], policy_defaults["params"], f"{strategy_path}.params"
            )
            config["update_strategy"] = policy
        return config

    def read(self, data: dict) -> ProblemDefinition:
        """Read the _DefinitionReader state.

        Args:
            data (dict): Serialized definition or result data to restore.

        Returns:
            ProblemDefinition: Read the _DefinitionReader state.
        """
        defaults = ProblemDefinition().to_dict()
        document = self.mapping(data, defaults, "document", ("quickstart",))
        root_data = document["root"]
        if not isinstance(root_data, dict):
            root_data = {}
        if root_data.get("kind") != "problem":
            self.note("default_fields", "root", fields="kind=problem")
            root_data = {**root_data, "kind": "problem"}
        root = self.node(ProblemDefinition._normalize_part_names(root_data), "root")
        if not isinstance(root, ProblemNode):
            root = ProblemNode(name=document["label"])
        for kind in (
            "geometry",
            "loads",
            "steps",
            "materials",
            "objective",
            "solver",
            "updater",
        ):
            if not any(node.kind == kind for node in root.children):
                self.note("default_fields", "root", fields=kind)
                root.add_child(NODE_TYPES[kind]())
        document["root"] = root
        problem = ProblemDefinition(**document)
        problem.resolve_references()
        return problem
