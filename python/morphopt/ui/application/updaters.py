"""Updater item construction and normalization, without Qt controls."""

from __future__ import annotations

from ...constants import CONSTANT
from ..model import registry as R
from ..model.configuration import symmetry_constraint, updater_item_defaults
from ..model.node_types.parts import BoundaryPartNode
from ..model.problem import SurfaceNode


def symmetry_item(item_type: str, surfaces: list[SurfaceNode]) -> dict | None:
    """Return symmetry item.

    Args:
        item_type (str): Registered interface type used to create a new collection item.
        surfaces (list[SurfaceNode]): Surface interfaces in boundary registration order:
            exterior first, followed by cavities.

    Returns:
        dict | None: Symmetry item.
    """
    item = symmetry_constraint(item_type)
    spec = R.SURFACE_SYMMETRY_CONSTRAINTS[item_type]
    compatible = [
        index
        for index, surface in enumerate(surfaces)
        if R.surface_factory_for_type(surface.surface_type) == spec.factory
    ]
    if not compatible or (spec.related_surface and len(compatible) < 2):
        return None
    if spec.related_surface:
        item["related_surface_index"] = None
    return item


def updater_item(item_type: str, category: str) -> dict:
    """Return updater item.

    Args:
        item_type (str): Registered interface type used to create a new collection item.
        category (str): Interface or asset category used to select compatible editors or
            renderers.

    Returns:
        dict: Updater item.
    """
    return {"type": item_type, "params": updater_item_defaults(item_type, category)}


def distance_matrix(
    stored,
    size: int,
    default: float = CONSTANT.UI.UPDATER_EDITOR.DEFAULT_INTER_SURFACE_DISTANCE,
) -> list[list[float | str]]:
    """Return distance matrix.

    Args:
        stored: Previously saved selection or configuration.
        size (int): Requested dimensions or size of the constructed object.
        default (float): Value used when no explicit value is supplied.

    Returns:
        list[list[float | str]]: Distance matrix.
    """
    rows: list[list[float | str]] = []
    if isinstance(stored, (list, tuple)):
        for row in stored:
            if isinstance(row, (list, tuple)):
                rows.append(
                    [value if isinstance(value, str) else float(value) for value in row]
                )
            elif isinstance(row, (int, float)):
                rows.append([float(row)])
    out = []
    for index in range(size):
        row = rows[index] if index < len(rows) else []
        out.append(row[:size] + [default] * (size - len(row)))
    return out


def specs_for(group: str, category: str):
    """Handle specs for for .

    Args:
        group (str): Named group containing the related interfaces or task configuration.
        category (str): Interface or asset category used to select compatible editors or
            renderers.
    """
    return tuple(
        node
        for node in R.UPDATER_CATALOG[category].values()
        if node.group == group and not node.hidden
    )


def find_spec(itype: str, category: str):
    """Handle find spec for .

    Args:
        itype (str): Registered interface-type name used to dispatch construction or field
            choices.
        category (str): Interface or asset category used to select compatible editors or
            renderers.
    """
    return R.UPDATER_CATALOG[category].get(itype)


from dataclasses import dataclass

from ..model.problem import Node, ProblemDefinition, UpdaterNode


@dataclass(frozen=True)
class UpdaterSection:
    """Describe one updater-editor section and its associated configuration group."""

    group: str
    config: dict
    index: int
    count: int
    target: Node | None


def updater_sections(
    updater: UpdaterNode,
    problem: ProblemDefinition,
    group: str | None = None,
    index: int | None = None,
) -> list[UpdaterSection]:
    """Return updater sections.

    Args:
        updater (UpdaterNode): Updater bound to the target whose policy or state is being
            evaluated.
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        group (str | None): Named group containing the related interfaces or task configuration.
        index (int | None): Zero-based position within the relevant collection.

    Returns:
        list[UpdaterSection]: Updater sections.
    """
    sections = []
    for kind, configs, target_for in (
        ("geometry", updater.geometry, problem.config_part_node),
        ("materials", updater.materials, problem.config_material_node),
    ):
        if group is not None and kind != group:
            continue
        selected = (
            min(max(index, 0), len(configs) - 1)
            if index is not None and configs
            else None
        )
        for position, config in enumerate(configs):
            if selected is None or position == selected:
                sections.append(
                    UpdaterSection(
                        kind, config, position, len(configs), target_for(config)
                    )
                )
    return sections


class UpdaterItems:
    """Shared ordered-item policy for objectives, penalties and symmetries."""

    def __init__(
        self, config: dict, group: str, category: str, problem: ProblemDefinition
    ):
        """Initialize UpdaterItems and its configuration state.

        Args:
            config (dict): Configuration dictionary for the selected model or updater interface.
            group (str): Named group containing the related interfaces or task configuration.
            category (str): Interface or asset category used to select compatible editors or
                renderers.
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
        """
        self.config, self.group, self.category, self.problem = (
            config,
            group,
            category,
            problem,
        )
        self.key = {
            "objectives": "objective_functions",
            "geometry_symmetry": "symmetry_constraints",
            "constraints": "constraints",
        }[category]

    @property
    def items(self) -> list[dict]:
        """Return items.

        Returns:
            list[dict]: Items.
        """
        return self.config.get(self.key, [])

    @property
    def surfaces(self):
        """Handle surfaces for UpdaterItems."""
        target = (
            self.problem.config_part_node(self.config)
            if self.group == "geometry"
            else None
        )
        return target.surfaces if isinstance(target, BoundaryPartNode) else []

    def specs(self) -> dict[str, type[Node]]:
        """Return specs.

        Returns:
            dict[str, type[Node]]: Specs.
        """
        if self.category == "geometry_symmetry":
            allowed = set(
                R.available_surface_symmetry_types(
                    surface.surface_type for surface in self.surfaces
                )
            )
            return {
                name: spec
                for name, spec in R.SURFACE_SYMMETRY_CONSTRAINTS.items()
                if name in allowed
            }
        return {spec.type_name: spec for spec in specs_for(self.group, self.category)}

    def spec(self, item: dict) -> type[Node] | None:
        """Return spec.

        Args:
            item (dict): Collection or view item selected for the operation.

        Returns:
            type[Node] | None: Spec.
        """
        if self.category == "geometry_symmetry":
            return R.SURFACE_SYMMETRY_CONSTRAINTS.get(item["type"])
        return find_spec(item["type"], self.category)

    def compatible_surfaces(self, spec: type[Node]):
        """Handle compatible surfaces for UpdaterItems.

        Args:
            spec (type[Node]): Field or interface schema describing valid values and available
                controls.
        """
        return [
            (index, surface)
            for index, surface in enumerate(self.surfaces)
            if R.surface_factory_for_type(surface.surface_type) == spec.factory
        ]

    def default_element_name(self) -> str:
        """Use the material's block, or the sole block of its owning Part.

        Returns:
            str: Use the material's block, or the sole block of its owning Part.
        """
        from .part_sets import PartSetCatalog

        material = self.problem.config_material_node(self.config)
        if material is None:
            return ""
        if material.elementname:
            return material.elementname
        elements = PartSetCatalog(self.problem).for_part(material.part).elements
        return elements[0] if len(elements) == 1 else ""

    def add(self, item_type: str) -> bool:
        """Add the UpdaterItems state.

        Args:
            item_type (str): Registered interface type used to create a new collection item.

        Returns:
            bool: Add the UpdaterItems state.
        """
        item = (
            symmetry_item(item_type, self.surfaces)
            if self.category == "geometry_symmetry"
            else updater_item(
                item_type,
                self.category,
            )
        )
        if item is None:
            return False
        if self.group == "materials" and item_type == "VolFrac":
            item["params"]["elementname"] = self.default_element_name()
        self.config.setdefault(self.key, []).append(item)
        return True

    def remove(self, item: dict) -> None:
        """Remove the UpdaterItems state.

        Args:
            item (dict): Collection or view item selected for the operation.
        """
        index = next(
            index for index, candidate in enumerate(self.items) if candidate is item
        )
        self.items.pop(index)

    def move(self, item: dict, offset: int) -> bool:
        """Move the UpdaterItems state.

        Args:
            item (dict): Collection or view item selected for the operation.
            offset (int): Signed plane or surface offset in model length units.

        Returns:
            bool: Move the UpdaterItems state.
        """
        source = next(
            index for index, candidate in enumerate(self.items) if candidate is item
        )
        target = source + offset
        if not 0 <= target < len(self.items):
            return False
        self.items[source], self.items[target] = self.items[target], self.items[source]
        return True


def editor_signature(
    problem: ProblemDefinition, sections: list[UpdaterSection], category: str | None
) -> tuple:
    """Structural changes which require rebuilding an updater page, excluding values.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        sections (list[UpdaterSection]): Editor-section identifiers included in the refresh.
        category (str | None): Interface or asset category used to select compatible editors or
            renderers.

    Returns:
        tuple: Structural changes which require rebuilding an updater page, excluding values.
    """
    records = []
    for section in sections:
        surfaces = (
            section.target.surfaces
            if isinstance(section.target, BoundaryPartNode)
            else []
        )
        item_order = tuple(
            tuple((id(item), item["type"]) for item in section.config.get(key, []))
            for key in ("objective_functions", "constraints", "symmetry_constraints")
        )
        records.append(
            (
                section.group,
                id(section.config),
                section.target.name if section.target else None,
                tuple(id(surface) for surface in surfaces),
                item_order,
            )
        )
    return (
        id(problem),
        category,
        tuple(records),
    )
