"""UI session for selecting and displaying archived optimization results."""

from __future__ import annotations

import codecs
import io
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from ...constants import CONSTANT
from ...postprocess import OptimizationArchive
from ...postprocess.history import History
from ...postprocess.snapshots import SavedComponent


@dataclass(frozen=True)
class ResultSelection:
    """The saved iteration shared by the observer and finite-element views."""

    folder: str
    iteration: int


class ResultSession:
    """Stateful UI reader for one result directory.

    Archive layout and data restoration live in :mod:`morphopt.postprocess`;
    this session keeps the selected folder, iteration, and loaded history while
    the archive indexes the selected iteration's VTK datasets.
    """

    def __init__(self) -> None:
        """Initialize ResultSession and its configuration state."""
        self.reset()

    def reset(self) -> None:
        """Reset the ResultSession state."""
        self.folder: str | None = None
        self._archive: OptimizationArchive | None = None
        self.history: History | None = None
        self.iteration = 0

    def bind(self, folder: str) -> bool:
        """Bind a result directory, retaining access to logs while a run starts.

        Args:
            folder (str): Directory containing the optimization run or archive.

        Returns:
            bool: Whether the folder already contains a task or saved design views.
        """
        normalized = str(Path(folder).resolve())
        if self.folder != normalized:
            self.reset()
            self.folder = normalized
            self._archive = OptimizationArchive(normalized)
        from .runs import OptimizationRunSession

        return OptimizationRunSession.is_result_folder(normalized)

    def load_iteration(self, folder: str, iteration: int) -> History:
        """Select a completed solve and read the history through that iteration.

        Args:
            folder (str): Directory containing the optimization run or archive.
            iteration (int): Iteration index associated with the saved or current model state.

        Returns:
            History: The selected history prefix.
        """
        normalized = str(Path(folder).resolve())
        if normalized != self.folder:
            self.bind(normalized)
        if self._archive is None:
            self._archive = OptimizationArchive(normalized)
        history = self._archive.load_history(int(iteration))
        self.folder = normalized
        self.iteration = int(iteration)
        self.history = history
        return history

    def load_design_component(
        self, component: SavedComponent, iteration: int
    ) -> SavedComponent:
        """Select a component in another iteration's snapshot.

        Args:
            component: Selected component with its category and registered name.
            iteration: One-based history row.

        Returns:
            Dataset index for the requested component and iteration.
        """
        return self._archive.design_view_component(
            component.category, component.name, iteration
        )

    def design_components(self) -> tuple[tuple[str, SavedComponent], ...]:
        """Return all components available for history export."""
        return self.fea_components()

    def fea_components(self) -> tuple[tuple[str, SavedComponent], ...]:
        """List parts and materials recorded in the selected design view.

        Returns:
            Pairs of category and saved component in display order.
        """
        return (
            self._archive.visualizable_components(self.iteration)
            if self._archive and self.iteration
            else ()
        )

    def deformation_mesh(self, case: str, iteration: int) -> Any | None:
        """Return deformation mesh.

        Args:
            case (str): Registered load-case name selecting the saved or current finite-element
                result.
            iteration (int): Iteration index associated with the saved or current model state.

        Returns:
            Any | None: Deformation mesh.
        """
        return (
            self._archive.deformation_mesh(case, iteration) if self._archive else None
        )

    def deformation_cases(self) -> tuple[str, ...]:
        """Return deformation cases.

        Returns:
            tuple[str, ...]: Deformation cases.
        """
        return self._archive.deformation_cases(self.iteration) if self._archive else ()

    @property
    def log_files(self) -> tuple[Path, ...]:
        """Return log files.

        Returns:
            tuple[Path, ...]: Log files.
        """
        return self._archive.log_files if self._archive else ()


class ResultLogReader:
    """Read appended UTF-8 log text without retaining open file handles."""

    def __init__(self) -> None:
        """Initialize ResultLogReader and its configuration state."""
        self.clear()

    def clear(self) -> None:
        """Clear the ResultLogReader state."""
        self.path: Path | None = None
        self._offset = 0
        self._decoder = io.IncrementalNewlineDecoder(
            codecs.getincrementaldecoder("utf-8")(errors="replace"), translate=True
        )

    def read(self, path: Path) -> tuple[bool, str]:
        """Return whether to replace the view and the newly available text.

        A new or truncated file replaces the view. Large files start at their last complete lines;
        each poll reads a bounded amount of recent text. The decoder retains UTF-8 characters split
        across writes.

        Args:
            path (Path): Filesystem path read, restored, or written by this operation.

        Returns:
            tuple[bool, str]: Whether to replace the view and the newly available text.
        """
        with path.open("rb") as stream:
            size = stream.seek(0, 2)
            replace = path != self.path or size < self._offset
            offset = 0 if replace else self._offset
            clipped = size - offset > CONSTANT.UI.OBSERVER.LOG_READ_MAXIMUM_BYTES
            if clipped:
                offset = size - CONSTANT.UI.OBSERVER.LOG_READ_MAXIMUM_BYTES
                replace = True
            stream.seek(offset)
            data = stream.read(CONSTANT.UI.OBSERVER.LOG_READ_MAXIMUM_BYTES)
            self._offset = stream.tell()
        self.path = path
        if replace:
            self._decoder.reset()
        if clipped:
            data = data.split(b"\n", 1)[-1]
        return replace, self._decoder.decode(data)
