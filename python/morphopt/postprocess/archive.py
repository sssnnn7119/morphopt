"""Shared access to one optimization run's saved state and result files."""

from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING, Any

from .history import History
from .snapshots import SavedComponent, Snapshot, snapshot_path

if TYPE_CHECKING:
    from .._bindings import torchfea


class OptimizationArchive:
    """Index saved iterations without importing archived task code."""

    def __init__(self, folder: str | Path) -> None:
        """Keep only the selected snapshot index in memory.

        Args:
            folder: Result directory containing log and scripts.
        """
        self.folder = Path(folder).resolve()
        self._snapshot_iteration = None
        self._snapshot = None

    @property
    def log_folder(self) -> Path:
        """Locate the log directory within the optimization archive.

        Returns:
            Path: Archive folder followed by log.
        """
        return self.folder / "log"

    @property
    def log_files(self) -> tuple[Path, ...]:
        """Saved text logs, available before the first completed iteration.

        Returns:
            tuple[Path, ...]: Saved text logs, available before the first completed iteration.
        """
        return tuple(
            sorted(path for path in self.log_folder.glob("*.log") if path.is_file())
        )

    def load_history(self, iteration: int | None = None) -> History:
        """Read the committed history through one optional step.

        Args:
            iteration: Last iteration to include. None reads the whole history.

        Returns:
            History: Recorded solver fields, objectives, metrics and optimizer state.
        """
        return History.read(self.log_folder, iteration)

    @property
    def completed_iteration(self) -> int:
        """Return the number of committed rows without decoding all fields on every UI poll."""
        path = self.log_folder / "history_record.csv"
        if not path.is_file():
            return 0
        with path.open("rb") as stream:
            next(stream, None)
            return sum(1 for line in stream if line.strip())

    @property
    def fea_folder(self) -> Path:
        """Locate saved finite-element models and solutions within the archive.

        Returns:
            Path: Log subdirectory named femodel&results.
        """
        return self.log_folder / "femodel&results"

    def fea_model_path(self, iteration: int) -> Path:
        """Resolve the native finite-element model filename for a completed iteration.

        Args:
            iteration (int): Iteration index associated with the saved or current model state.

        Returns:
            Path: Model archive path ending in femodel_ITERATION.tfea; existence is not checked.
        """
        return self.fea_folder / f"femodel_{iteration}.tfea"

    def fea_result_path(self, case: str, iteration: int) -> Path:
        """Resolve the native solution filename for a named case and iteration.

        Args:
            case (str): Registered load-case name selecting the saved or current finite-element
                result.
            iteration (int): Iteration index associated with the saved or current model state.

        Returns:
            Path: Solution archive path ending in result_CASE_iter_ITERATION.tres; existence is not
                checked.
        """
        return self.fea_folder / f"result_{case}_iter_{iteration}.tres"

    def fea_iterations(self) -> tuple[int, ...]:
        """List iterations with an archived finite-element model.

        Returns:
            tuple[int, ...]: Iteration numbers with saved .tfea files.
        """
        return tuple(
            sorted(
                int(match[1])
                for path in self.fea_folder.glob("femodel_*.tfea")
                if (match := re.fullmatch(r"femodel_(\d+)\.tfea", path.name))
            )
        )

    def deformation_cases(self, iteration: int | None = None) -> tuple[str, ...]:
        """Return archived load-case names in their recorded order.

        Args:
            iteration: One-based history row. None selects the latest completed solve.

        Returns:
            tuple[str, ...]: Archived load-case names in their recorded order.
        """
        scene = self.snapshot(
            self.completed_iteration if iteration is None else iteration
        )
        return scene.cases if scene else ()

    def deformation_mesh(self, case: str, iteration: int) -> Any | None:
        """Reconstruct the assembly surface for a completed load case.

        Args:
            case (str): Registered load-case name.
            iteration (int): One-based history row identifying the solved mesh.

        Returns:
            pv.PolyData | None: Deformed exterior of all instances, or None if unavailable.
        """
        scene = self.snapshot(iteration)
        return scene.deformation_mesh(case) if scene else None

    def snapshot(self, iteration: int) -> Snapshot | None:
        """Read the VTM index once per selected iteration.

        Args:
            iteration: One-based history row identifying the solved model.

        Returns:
            The selected snapshot index, or None if its file is absent.
        """
        if self._snapshot_iteration != iteration:
            path = snapshot_path(self.log_folder, iteration)
            if not path.is_file():
                return None
            self._snapshot = Snapshot(path)
            self._snapshot_iteration = iteration
        return self._snapshot

    def visualizable_components(
        self, iteration: int | None = None
    ) -> tuple[tuple[str, SavedComponent], ...]:
        """List design views recorded in the selected snapshot.

        Args:
            iteration: One-based history row. None selects the latest completed solve.

        Returns:
            Pairs of category and component in the saved display order.
        """
        scene = self.snapshot(
            self.completed_iteration if iteration is None else iteration
        )
        return (
            tuple((item.category, item) for item in scene.components.values())
            if scene
            else ()
        )

    def design_view_component(
        self, category: str, name: str, iteration: int
    ) -> SavedComponent:
        """Select a component's saved meshes for one completed iteration.

        Args:
            category: Part or Material.
            name: Component name within its category.
            iteration: One-based history row.

        Returns:
            Dataset index for the selected component.
        """
        scene = self.snapshot(iteration)
        if scene is None:
            raise FileNotFoundError(snapshot_path(self.log_folder, iteration))
        return scene.components[category, name]


@dataclass(frozen=True)
class IterationModel:
    """Reference to one saved finite-element model and optional load case."""

    folder: str
    iteration: int
    case: str | None = None

    @property
    def model_path(self) -> Path:
        """Resolve this snapshot's saved finite-element model path.

        Returns:
            Path: Native model archive associated with the snapshot iteration.
        """
        return OptimizationArchive(self.folder).fea_model_path(self.iteration)

    @property
    def result_path(self) -> Path | None:
        """Resolve this snapshot's optional named load-case solution path.

        Returns:
            Path | None: Native solution archive path, or None when no case is selected.
        """
        if self.case is None:
            return None
        return OptimizationArchive(self.folder).fea_result_path(
            self.case, self.iteration
        )

    @staticmethod
    def iterations(folder: str) -> tuple[int, ...]:
        """List completed iterations with an available saved finite-element model.

        Args:
            folder (str): Directory containing the optimization run or archive.

        Returns:
            tuple[int, ...]: Available model iteration indices in increasing order.
        """
        return OptimizationArchive(folder).fea_iterations()

    def cases(self) -> tuple[str, ...]:
        """List load cases with an existing solution at this snapshot iteration.

        Returns:
            tuple[str, ...]: Available solution case names in archive registration order.
        """
        archive = OptimizationArchive(self.folder)
        index = archive.fea_folder / "load_cases.json"
        if not index.is_file():
            return ()
        return tuple(
            case
            for case in json.loads(index.read_text(encoding="utf-8"))
            if archive.fea_result_path(case, self.iteration).is_file()
        )


def validate_result(controller, result) -> None:
    """Check load names and coordinate count against the initialized model.

    Args:
        controller: Initialized controller for the selected iteration.
        result: Native solution snapshot to validate.

    Returns:
        None: Raises ValueError for incompatible state dimensions or unknown loads.
    """
    assembly = controller.assembly
    condition = result.work_condition
    if (
        result.model_hash != controller.definition.get_model_hash()
        or result.converged
        and (result.gc is None or result.gc.numel() != assembly.get_num_gc_dofs())
        or not condition.load_parameters.keys() <= controller.definition.loads.keys()
    ):
        raise ValueError("The result does not belong to this finite-element model.")


def load_solved_model(
    model_path: str | Path,
    result_path: str | Path,
) -> tuple[torchfea.FEAController, torchfea.solver.StaticResult]:
    """Load an archived controller and solution on the CPU.

    Args:
        model_path (str | Path): Path to the native model file.
        result_path (str | Path): Path to the native result file.

    Returns:
        tuple[torchfea.FEAController, torchfea.solver.StaticResult]: Initialized controller and
            validated solution.
    """
    from .._bindings import torchfea

    controller = torchfea.load_model(model_path, devices="cpu")
    controller.initialize()
    result = torchfea.solver.StaticResult.load(result_path)
    validate_result(controller, result)
    return controller, result


def last_completed_iteration(folder: str | Path) -> int:
    """Return a run's latest saved iteration without retaining an archive.

    Args:
        folder (str | Path): Directory containing the optimization run or archive.

    Returns:
        int: A run's latest saved iteration without retaining an archive.
    """
    return OptimizationArchive(folder).completed_iteration
