"""Optimization-process lifecycle independent from observer widgets."""

from __future__ import annotations

import subprocess
import time
from copy import deepcopy
from dataclasses import dataclass
from enum import Enum
from pathlib import Path

from ...postprocess import last_completed_iteration
from .. import launcher
from ..i18n import localized_message
from ..model.problem import ProblemDefinition


class RunMode(str, Enum):
    """Distinguish a new optimization process from continuation of an archived run."""

    FRESH = "fresh"
    CONTINUE = "continue"


class RunSourceKind(str, Enum):
    """Identify whether a run starts from a UI definition, Python script, or archived checkpoint."""

    DEFINITION = "definition"
    PYTHON = "py"
    CONTINUE = "continue"


@dataclass(frozen=True)
class RunSource:
    """Typed source selected for the next optimization run."""

    kind: RunSourceKind
    path: str = ""
    label: str = ""


class OptimizationRunSession:
    """Own one UI-launched process and its result-discovery state."""

    def __init__(self):
        """Initialize OptimizationRunSession and its configuration state."""
        self.process: subprocess.Popen | None = None
        self.mode: RunMode | None = None
        self.folder: str | None = None
        self.fresh_root = ""
        self.fresh_label = ""
        self.started_at = 0.0
        self.definition: ProblemDefinition | None = None
        self.source: RunSource | None = None
        self.last_iteration = 0
        self.output_id = 0
        self._inputs = None
        self._reported_folder = None
        self._reader = None
        self.log = RunLog()

    @property
    def active(self) -> bool:
        """Whether the observer still owns a process awaiting final polling.

        Returns:
            bool: True if the observer still owns a process awaiting final polling.
        """
        return self.process is not None

    def set_definition(self, problem: ProblemDefinition) -> None:
        """Stage an independent definition for the next run without stopping this one.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.
        """
        self.definition = deepcopy(problem)
        if not self.active:
            self.source = None

    def select_source(self, source: RunSource) -> None:
        """Select source.

        Args:
            source (RunSource): Source object, path, or metadata from which the operation reads its
                input.
        """
        self._ensure_idle()
        if source.kind is RunSourceKind.CONTINUE:
            if not self.is_result_folder(source.path):
                raise ValueError(localized_message("ui.errors.runs.missing_archive"))
            self.adopt(source.path)
        else:
            self.clear_result()
        self.source = source

    def start_selected(
        self, target_iteration: int | None = None, **options
    ) -> subprocess.Popen:
        """Start selected.

        Args:
            target_iteration (int | None): Completed iteration to restore; None selects the latest
                saved iteration.

        Returns:
            subprocess.Popen: Start selected.
        """
        source = self.source
        if source is None:
            raise ValueError(
                localized_message("ui.errors.runs.select_a_task_source_first")
            )
        if source.kind is RunSourceKind.DEFINITION:
            if self.definition is None:
                raise ValueError(
                    localized_message(
                        "ui.errors.runs.no_definition_is_bound_to_this_run"
                    )
                )
            process = self.start_definition(self.definition)
        elif source.kind is RunSourceKind.PYTHON:
            process = self.start_python(source.path)
        else:
            process = self.start_continue(source.path, target_iteration, **options)
        self.last_iteration = (
            (target_iteration or 0) if source.kind is RunSourceKind.CONTINUE else 0
        )
        self.source = None
        return process

    def poll(self) -> RunProgress:
        """Return poll.

        Returns:
            RunProgress: Poll.
        """
        exit_code = self.process.poll() if self.process is not None else None
        if (
            exit_code is not None
            and self._reader is not None
            and self._reader.is_alive()
        ):
            # The child can exit before its buffered Result line is delivered.
            exit_code = None
        previous = self.folder
        self.discover_folder()
        iteration = last_completed_iteration(self.folder) if self.folder else 0
        changed = previous != self.folder or iteration != self.last_iteration
        self.last_iteration = iteration
        finished = exit_code is not None
        if finished:
            self.release_finished()
        return RunProgress(self.folder, iteration, changed, finished, exit_code)

    def stream_output(self, callback) -> None:
        """Read the worker pipe off the UI thread; callback receives run id and text.

        Args:
            callback: Callback invoked with the operation's documented result or change event.
        """
        import threading

        self.output_id += 1
        self.log.clear()
        process, output_id = self.process, self.output_id
        if process is None or process.stdout is None:
            return
        stream = process.stdout

        def read() -> None:
            try:
                for raw in iter(stream.readline, b""):
                    line = raw.decode("utf-8", errors="replace")
                    if (
                        line.startswith("Result: ")
                        and output_id == self.output_id
                        and self._reported_folder is None
                    ):
                        self._reported_folder = line.removeprefix("Result: ").rstrip(
                            "\r\n"
                        )
                    callback(output_id, line)
            finally:
                stream.close()

        self._reader = threading.Thread(
            target=read, name="morphopt-ui-output-reader", daemon=True
        )
        self._reader.start()

    def consume_output(self, output_id: int, text: str) -> str | None:
        """Return consume output.

        Args:
            output_id (int): Run-output generation identifier used to reject stale subprocess
                messages.
            text (str): Text displayed, parsed, or inserted by this operation.

        Returns:
            str | None: Consume output.
        """
        return self.log.consume(text) if output_id == self.output_id else None

    def adopt(self, folder: str) -> None:
        """Return adopt.

        Args:
            folder (str): Directory containing the optimization run or archive.
        """
        self._ensure_idle()
        self._reported_folder = None
        self.folder = str(Path(folder).resolve())
        self.last_iteration = 0
        self.process = None
        self.mode = None

    def clear_result(self) -> None:
        """Forget the browsed result before selecting a fresh task source."""
        self._ensure_idle()
        self._reported_folder = None
        self.folder = None
        self.fresh_root = ""
        self.fresh_label = ""
        self.started_at = 0.0
        self.last_iteration = 0

    def start_definition(
        self, problem: ProblemDefinition, *, iterations: int | None = None
    ) -> subprocess.Popen:
        """Start definition.

        Args:
            problem (ProblemDefinition): Editable problem definition shared by the UI application
                services.

        Returns:
            subprocess.Popen: Start definition.
        """
        self._ensure_idle()
        definition = deepcopy(problem)
        started_at = time.time()
        options = {"iterations": iterations} if iterations is not None else {}
        self._inputs, process = launcher.run_job(definition, **options)
        self.definition = definition
        self.source = None
        self.last_iteration = 0
        self.process = process
        self._reported_folder = None
        self.mode = RunMode.FRESH
        self.folder = None
        self.fresh_root = launcher.run_root_for(problem)
        self.fresh_label = launcher.sanitize_name(problem.label)
        self.started_at = started_at
        return process

    def start_python(self, path: str) -> subprocess.Popen:
        """Start python.

        Args:
            path (str): Filesystem path read, restored, or written by this operation.

        Returns:
            subprocess.Popen: Start python.
        """
        self._ensure_idle()
        started_at = time.time()
        root, label, process = launcher.run_py_definition(path)
        self.source = None
        self.last_iteration = 0
        self.process = process
        self._reported_folder = None
        self.mode = RunMode.FRESH
        self.folder = None
        self.fresh_root = root
        self.fresh_label = label
        self.started_at = started_at
        return process

    def start_continue(
        self,
        folder: str,
        target_iteration: int | None,
        **options,
    ) -> subprocess.Popen:
        """Start continue.

        Args:
            folder (str): Directory containing the optimization run or archive.
            target_iteration (int | None): Completed iteration to restore; None selects the latest
                saved iteration.

        Returns:
            subprocess.Popen: Start continue.
        """
        self._ensure_idle()
        device, workers = launcher.parse_run_options(folder)
        options.setdefault("device", device)
        options.setdefault("solver_devices", workers)
        process = launcher.run_continue(
            folder, target_iteration=target_iteration, **options
        )
        self.process = process
        self._reported_folder = None
        self.mode = RunMode.CONTINUE
        self.folder = (
            None if options.get("keep_original") else str(Path(folder).resolve())
        )
        self.started_at = time.time()
        return process

    @staticmethod
    def is_result_folder(folder: str) -> bool:
        """Return is result folder.

        Args:
            folder (str): Directory containing the optimization run or archive.

        Returns:
            bool: Is result folder.
        """
        root = Path(folder)
        return OptimizationRunSession.can_resume(folder) or (
            (root / "log" / "history_record.csv").is_file()
            and (root / "log" / "views").is_dir()
        )

    @staticmethod
    def can_resume(folder: str) -> bool:
        """Continuation requires the archived task script."""
        return (Path(folder) / "scripts" / "MAIN_SCRIPT_FOR_RESTART.morph").is_file()

    def discover_folder(self) -> str | None:
        """Resolve the timestamped result folder of a fresh process.

        Returns:
            str | None: Resolve the timestamped result folder of a fresh process.
        """
        if self._reported_folder:
            self.folder = self._reported_folder
            return self.folder
        if self.mode is not RunMode.FRESH or self._inputs is not None:
            return self.folder
        candidate = launcher.latest_result_dir(self.fresh_root, self.fresh_label)
        if candidate is None:
            return None
        if Path(candidate).stat().st_mtime < self.started_at - 2:
            return None
        self.folder = str(Path(candidate).resolve())
        return self.folder

    def has_exited(self) -> bool:
        """Return has exited.

        Returns:
            bool: Has exited.
        """
        return self.process is not None and self.process.poll() is not None

    def release_finished(self) -> None:
        """Return release finished."""
        if self.has_exited():
            self.process = None
            self.mode = None
            self._release_inputs()

    def _release_inputs(self):
        """Release only temporary task files created for this session."""
        self._reader = None
        if self._inputs is not None:
            self._inputs.cleanup()
            self._inputs = None

    def stop(self) -> None:
        """Stop the worker and retain its last saved result as a resumable task."""
        if not self.active:
            return
        self.discover_folder()
        launcher.stop_job(self.process)
        if self._reader is not None:
            self._reader.join(timeout=1)
        # A fresh worker may create its result folder while it is stopping.
        self.discover_folder()
        self._release_inputs()
        self.process = None
        self.mode = None
        self.last_iteration = (
            last_completed_iteration(self.folder) if self.folder else 0
        )
        if self.folder and self.can_resume(self.folder) and self.last_iteration > 0:
            # Selecting via adopt() would reset progress for the displayed result.
            self.source = RunSource(
                RunSourceKind.CONTINUE,
                path=self.folder,
                label=Path(self.folder).name,
            )
        else:
            self.source = None

    def _ensure_idle(self) -> None:
        if self.active:
            raise RuntimeError(
                localized_message(
                    "ui.errors.runs.an_optimization_process_is_already_active"
                )
            )


@dataclass(frozen=True)
class RunProgress:
    """Report result-directory discovery, completed iterations, and process termination to the UI."""

    folder: str | None
    iteration: int
    changed: bool
    finished: bool = False
    exit_code: int | None = None


class RunLog:
    """Normalize terminal redraws into a text log with stable table headers."""

    def __init__(self):
        """Initialize RunLog and its configuration state."""
        self.headers: set[str] = set()

    def clear(self) -> None:
        """Clear the RunLog state."""
        self.headers.clear()

    def consume(self, text: str) -> str | None:
        """Return consume.

        Args:
            text (str): Text displayed, parsed, or inserted by this operation.

        Returns:
            str | None: Consume.
        """
        import re

        redraw = bool(re.search(r"\x1b\[[0-9;]*[ABEFG]", text))
        line = re.sub(r"\x1b(?:\[[0-?]*[ -/]*[@-~]|[@-_])", "", text).replace(
            "\r\n", "\n"
        )
        line = line.rsplit("\r", 1)[-1].rstrip("\n")
        if not line:
            return None
        words = line.strip().lower().split()
        if len(words) >= 3 and words[0] == "iter" and "total" in words:
            key = " ".join(line.split())
            if redraw and key in self.headers:
                return None
            self.headers.add(key)
        return line
