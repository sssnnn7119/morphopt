"""Run the MorphOpt executable using the active Python environment."""

import os
import subprocess
import sys
from collections.abc import Sequence
from importlib import metadata
from importlib.util import find_spec
from pathlib import Path
from typing import NoReturn


def _executable() -> Path:
    """Locate the native CLI without searching PATH for the Python entry point.

    Returns:
        The explicit executable, bundled binary or local CMake build.
    """
    if override := os.environ.get("MORPHOPT_EXECUTABLE"):
        return Path(override).expanduser().absolute()
    package = Path(__file__).resolve().parent
    binary = package / "bin" / "morphopt"
    if binary.is_file():
        return binary
    if package.parent.name == "python":
        build = package.parents[1] / "build" / "morphopt"
        if build.is_file():
            return build
    raise FileNotFoundError(
        "Build morphopt or set MORPHOPT_EXECUTABLE to the native CLI"
    )


def _environment() -> dict[str, str]:
    """Locate native dependencies without importing PyTorch or changing the parent.

    Returns:
        Child environment with package libraries and user overrides.
    """
    env = os.environ.copy()
    env.setdefault("MORPHOPT_PYTHON", sys.executable)
    libraries = []
    for package in ("torch", "cpgeo"):
        spec = find_spec(package)
        if spec and spec.origin:
            libraries.append(str(Path(spec.origin).parent / "lib"))
    if libraries:
        if current := env.get("LD_LIBRARY_PATH"):
            libraries.append(current)
        env["LD_LIBRARY_PATH"] = os.pathsep.join(libraries)

    # The Gmsh and MKL wheels install their libraries outside site-packages.
    for key, package, names in (
        ("TORCHFEA_GMSH_LIBRARY", "gmsh", ("libgmsh.so.4.15",)),
        (
            "PYPARDISO_MKL_RT",
            "mkl",
            ("libmkl_rt.so.3", "libmkl_rt.so.2", "libmkl_rt.so"),
        ),
    ):
        if key in env:
            continue
        try:
            files = metadata.files(package) or ()
        except metadata.PackageNotFoundError:
            continue
        for entry in files:
            if entry.name in names and entry.locate().is_file():
                env[key] = str(entry.locate().resolve())
                break
    return env


def main() -> NoReturn:
    """Forward the original command line and signals to the C++ executable.

    Returns:
        Never returns on success. The executable replaces the launcher.
    """
    binary = _executable()
    os.execve(binary, ["morphopt", *sys.argv[1:]], _environment())


def check(task: str | Path) -> None:
    """Check a task without running an optimization.

    Args:
        task: Path to a .morph file.

    Returns:
        None. The CLI prints the validated configuration.

    Raises:
        subprocess.CalledProcessError: Task validation failed.
    """
    subprocess.run([_executable(), "check", task], env=_environment(), check=True)


def _optimize(
    args: list[str],
    device: str,
    iterations: int | None,
    solver_devices: Sequence[str] | None,
) -> Path:
    """Stream native output and read the result directory selected by the kernel.

    Args:
        args: Subcommand, input path and command-specific flags.
        device: Main optimization device.
        iterations: Number of new steps or None to run continuously.
        solver_devices: Workers in load-case assignment order.

    Returns:
        The directory reported by the native CLI.
    """
    args.extend(["--device", device])
    if iterations is not None:
        args.extend(["--iterations", str(iterations)])
    if solver_devices:
        devices = (
            solver_devices
            if isinstance(solver_devices, str)
            else ",".join(solver_devices)
        )
        args.extend(["--solver-devices", devices])

    command = [_executable(), *args]
    result = None
    with subprocess.Popen(
        command, env=_environment(), stdout=subprocess.PIPE, text=True
    ) as process:
        try:
            assert process.stdout is not None
            for line in process.stdout:
                print(line, end="", flush=True)
                if result is None and line.startswith("Result: "):
                    result = Path(line.removeprefix("Result: ").rstrip("\n"))
            status = process.wait()
        except BaseException:
            process.kill()
            raise
    if status:
        raise subprocess.CalledProcessError(status, command)
    if result is None:
        raise RuntimeError("The CLI did not report a result directory")
    return result


def run(
    task: str | Path,
    *,
    device: str,
    iterations: int | None = None,
    solver_devices: Sequence[str] | None = None,
    output: str | Path | None = None,
) -> Path:
    """Start a new optimization and wait for it to finish.

    Args:
        task: Path to a .morph file.
        device: Main device such as "cpu" or "cuda:0".
        iterations: Positive number of steps. Omit to run until interrupted.
        solver_devices: One device per worker. Defaults to the main device.
        output: Parent directory overriding the task's result_folder.

    Returns:
        The new result directory.

    Raises:
        subprocess.CalledProcessError: The native optimization failed.
    """
    args = ["run", os.fspath(task)]
    if output is not None:
        args.extend(["--output", os.fspath(output)])
    return _optimize(args, device, iterations, solver_devices)


def resume(
    run_dir: str | Path,
    *,
    device: str,
    iterations: int | None = None,
    solver_devices: Sequence[str] | None = None,
    start_step: int | None = None,
    keep_original: bool = False,
) -> Path:
    """Continue a saved .morph task and wait for it to finish.

    Args:
        run_dir: Existing result directory.
        device: Main device for the resumed run.
        iterations: Positive number of new steps. Omit to run until interrupted.
        solver_devices: One device per worker. Defaults to the main device.
        start_step: First step to recompute, counting from one. Defaults to the
            next step. Recomputing replaces that step and all later results.
        keep_original: Continue in a new directory and preserve the original run.

    Returns:
        The resumed or newly created result directory.

    Raises:
        subprocess.CalledProcessError: The native optimization failed.
    """
    args = ["resume", os.fspath(run_dir)]
    if start_step is not None:
        args.extend(["--start-step", str(start_step)])
    if keep_original:
        args.append("--keep-original")
    return _optimize(args, device, iterations, solver_devices)
