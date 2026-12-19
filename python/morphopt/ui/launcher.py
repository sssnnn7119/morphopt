"""Start native tasks in a dedicated process group owned by the observer."""

from __future__ import annotations

import json
import os
import re
import signal
import subprocess
import sys
from collections.abc import Sequence
from pathlib import Path
from tempfile import TemporaryDirectory

from ..cli import _executable
from ..utils.paths import sanitize_name
from .model.problem import ProblemDefinition
from .processes import worker_environment

#: where UI-launched runs are written by default (job cwd)
UI_RUN_DIR = os.path.join(os.getcwd(), "ui_runs")


def _start_headless_process(
    command: Sequence[str], working_directory: str
) -> subprocess.Popen:
    """Start one UI-managed job in its own process group.

    All launch paths use this helper so Stop can reliably terminate spawned worker children and
    PyVista consistently selects PySide6 when a job imports visualization-adjacent dependencies.
    The job's combined output is piped back to :class:`ObserverControls` for display in the UI.

    Args:
        command (Sequence[str]): Subprocess command and arguments in execution order.
        working_directory (str): Working directory of the launched process.

    Returns:
        subprocess.Popen: Start one UI-managed job in its own process group.
    """
    binary = None if command[0] == sys.executable else Path(command[0])
    process_options = (
        {
            "creationflags": subprocess.CREATE_NEW_PROCESS_GROUP
            | subprocess.CREATE_NO_WINDOW
        }
        if os.name == "nt"
        else {"start_new_session": True}
    )
    return subprocess.Popen(
        list(command),
        cwd=working_directory,
        env=worker_environment(binary),
        **process_options,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        bufsize=0,
    )


def run_root_for(problem: ProblemDefinition, base: str | None = None) -> str:
    """Absolute directory that will contain ``<label>_T<timestamp>/`` folders.

    Args:
        problem (ProblemDefinition): Editable problem definition shared by the UI application
            services.
        base (str | None): Base class or root configuration from which the selected declaration
            is constructed.

    Returns:
        str: Absolute directory that will contain ``<label>_T<timestamp>/`` folders.
    """
    if base is None:
        base = UI_RUN_DIR
    os.makedirs(base, exist_ok=True)
    rf = problem.result_folder or ".results/"
    if not os.path.isabs(rf):
        rf = os.path.join(base, rf)
    return rf


def run_job(
    problem: ProblemDefinition,
    workdir: str | None = None,
    *,
    iterations: int | None = None,
) -> tuple[TemporaryDirectory, subprocess.Popen]:
    """Launch the edited task independently of its original file.

    Args:
        problem: Definition including unsaved edits and launch devices.
        workdir: Optional working directory for relative result paths.
        iterations: Optional number of steps.

    Returns:
        Temporary input owner and child process. The caller keeps the input
        alive until the child has finished reading it.
    """
    base = Path(workdir or UI_RUN_DIR).resolve()
    base.mkdir(parents=True, exist_ok=True)
    inputs = TemporaryDirectory(prefix="morphopt-ui-")
    task = Path(inputs.name) / "task.morph"
    try:
        task.write_text(
            json.dumps(problem.to_dict(), ensure_ascii=False), encoding="utf-8"
        )
        args = [
            str(_executable()),
            "run",
            str(task),
            "--output",
            run_root_for(problem, str(base)),
        ]
        workers = problem.solver.process_devices if problem.solver else []
        args.extend(_options(problem.device, workers, iterations))
        return inputs, _start_headless_process(args, str(base))
    except BaseException:
        inputs.cleanup()
        raise


def _options(device: str, workers: Sequence[str], iterations: int | None) -> list[str]:
    """Build launch flags for the main device and solver workers."""
    args = ["--device", device]
    if workers:
        args.extend(["--solver-devices", ",".join(workers)])
    if iterations is not None:
        args.extend(["--iterations", str(iterations)])
    return args


def run_continue(
    path_result: str,
    target_iteration: int | None = None,
    device: str = "cpu",
    solver_devices: Sequence[str] = (),
    keep_original: bool = False,
    iterations: int | None = None,
) -> subprocess.Popen:
    """Continue a native result after a completed iteration.

    Args:
        path_result: Result directory containing the archived .morph task.
        target_iteration: Last completed step to keep. None keeps all.
        device: Main optimization device.
        solver_devices: Device assigned to each solver worker.
        keep_original: Write a separate continuation and retain the original.
        iterations: Optional number of additional steps.

    Returns:
        Running native process.
    """
    root = Path(path_result).resolve()
    args = [
        str(_executable()),
        "resume",
        str(root),
        *_options(device, solver_devices, iterations),
    ]
    if target_iteration is not None:
        args.extend(["--start-step", str(target_iteration + 1)])
    if keep_original:
        args.append("--keep-original")
    return _start_headless_process(args, str(root.parent))


def parse_job_location(py_path: str) -> tuple[str, str]:
    """Read where a definition script writes its results.

    A runnable definition declares ``opt_label`` and ``path_result_folder`` in
    ``Controller.__init__``; results go to ``<path_result_folder>/<opt_label>_T*`` relative to
    the script's directory.  Falls back to ``.results/`` + script stem when the file does not
    carry them.

    Args:
        py_path (str): Path to the Python task script.

    Returns:
        tuple[str, str]: Read where a definition script writes its results.
    """
    label = os.path.splitext(os.path.basename(py_path))[0]
    folder = ".results/"
    try:
        text = Path(py_path).read_text(encoding="utf-8")
    except OSError:
        text = ""
    m = re.search(r"\bopt_label\s*=\s*(['\"])(.*?)\1", text)
    if m:
        label = m.group(2)
    m = re.search(r"\bpath_result_folder\s*=\s*(['\"])(.*?)\1", text)
    if m:
        folder = m.group(2)
    py_dir = os.path.dirname(os.path.abspath(py_path))
    if not os.path.isabs(folder):
        folder = os.path.join(py_dir, folder)
    return os.path.normpath(folder), sanitize_name(label)


def run_py_definition(
    py_path: str, workdir: str | None = None
) -> tuple[str, str, subprocess.Popen]:
    """Run an existing definition ``.py`` from scratch (headless job).

    The script keeps its own result location (``opt_label`` + ``path_result_folder``), so the
    caller can discover the fresh result with :func:`latest_result_dir`.  Returns ``(root,
    label, process)``.

    Args:
        py_path (str): Path to the Python task script.
        workdir (str | None): Working directory in which the subprocess executes.

    Returns:
        tuple[str, str, subprocess.Popen]: Run an existing definition ``.py`` from scratch
            (headless job).
    """
    if workdir is None:
        workdir = os.path.dirname(os.path.abspath(py_path))
    os.makedirs(workdir, exist_ok=True)
    root, label = parse_job_location(py_path)
    proc = _start_headless_process([sys.executable, os.path.abspath(py_path)], workdir)
    return root, label, proc


def stop_job(proc: subprocess.Popen | None) -> None:
    """Terminate the launched task's process tree using the platform API.

    Args:
        proc (subprocess.Popen | None): Subprocess instance being polled or stopped.
    """
    if proc is None or proc.poll() is not None:
        return
    if os.name == "nt":
        result = subprocess.run(
            ["taskkill", "/PID", str(proc.pid), "/T", "/F"],
            check=False,
            capture_output=True,
            text=True,
            errors="replace",
            timeout=10,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        if result.returncode and proc.poll() is None:
            raise RuntimeError(result.stderr.strip() or result.stdout.strip())
        proc.wait(timeout=3)
        return
    try:
        os.killpg(proc.pid, signal.SIGTERM)
    except (ProcessLookupError, PermissionError):
        proc.terminate()
    # give it a moment, then force kill if it is still alive
    try:
        proc.wait(timeout=3)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            proc.kill()
        proc.wait(timeout=3)


def latest_result_dir(run_root: str, label: str) -> str | None:
    """Newest ``<run_root>/<label>_T*`` folder (for auto-discovering a run).

    Args:
        run_root (str): Root directory in which newly created optimization results are
            discovered.
        label (str): Human-readable label associated with the definition or result.

    Returns:
        str | None: Newest ``<run_root>/<label>_T*`` folder (for auto-discovering a run).
    """
    if not run_root or not label or not Path(run_root).is_dir():
        return None
    matches = sorted(
        str(path)
        for path in Path(run_root).iterdir()
        if path.is_dir() and path.name.startswith(label + "_T")
    )
    return matches[-1] if matches else None


def parse_run_options(folder: str) -> tuple[str, list[str]]:
    """Recover the last launch devices from the native run log.

    Args:
        folder: Result directory.

    Returns:
        Main device and ordered solver devices.
    """
    log = Path(folder) / "log" / "morphopt.log"
    settings = ("cpu", [])
    if log.is_file():
        with log.open(encoding="utf-8", errors="replace") as stream:
            for line in stream:
                match = re.search(
                    r"Start step: \d+, device: (\S+), solver devices: (\[.*?\])", line
                )
                if match:
                    try:
                        settings = match[1], json.loads(match[2])
                    except json.JSONDecodeError:
                        continue
    return settings
