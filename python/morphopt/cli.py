"""Run the MorphOpt executable using the active Python environment."""

import os
import subprocess
import sys
from collections.abc import Sequence
from importlib import metadata
from importlib.util import find_spec
from pathlib import Path
from typing import NoReturn

_GMSH = {
    "linux": ("libgmsh.so.4.15",),
    "win32": ("gmsh-4.15.dll",),
    "darwin": ("libgmsh.4.15.dylib",),
}
_MKL = {
    "linux": ("libmkl_rt.so", "libmkl_rt.so.3", "libmkl_rt.so.2", "libmkl_rt.so.1"),
    "win32": ("mkl_rt.dll", "mkl_rt.3.dll", "mkl_rt.2.dll", "mkl_rt.1.dll"),
}


def _executable(*, desktop: bool = False) -> Path:
    """Locate a native program without searching PATH for the Python entry point.

    Args:
        desktop: Select the desktop application instead of the optimization engine.

    Returns:
        The explicit executable or the binary installed with this package.
    """
    variable = "MORPHOPT_UI_EXECUTABLE" if desktop else "MORPHOPT_EXECUTABLE"
    if override := os.environ.get(variable):
        return Path(override).expanduser().absolute()
    package = Path(__file__).resolve().parent
    name = "morphopt-ui" if desktop else "morphopt"
    if sys.platform == "win32":
        name += ".exe"
    binary = package / "bin" / name
    if binary.is_file():
        return binary
    raise FileNotFoundError(f"Install morphopt or set {variable} to the native {name}")


def _runtime_library(
    package: str, names: tuple[str, ...], directories: Sequence[Path], private: Path
) -> Path | None:
    """Locate an SDK, bundled or installed runtime library.

    Args:
        package: Python distribution recording the runtime.
        names: Supported library names in preference order.
        directories: Fallback locations for environments without wheel metadata.
        private: Native libraries distributed with the executable.

    Returns:
        Absolute path to the selected runtime, or None to use TorchFEA's search.
    """
    if package == "gmsh" and (sdk := os.environ.get("GMSH_ROOT")):
        root = Path(sdk).expanduser()
        directories = [root / d for d in ("lib", "lib64", "bin", "Library/bin", "")]
        files = ()
    elif package == "gmsh" and (private / names[0]).is_file():
        # A full Conda lib directory can shadow the compiler's C++ runtime.
        return private / names[0]
    else:
        try:
            files = metadata.files(package) or ()
        except metadata.PackageNotFoundError:
            files = ()
    installed = {entry.name: entry for entry in files if entry.name in names}
    for name in names:
        if name in installed:
            path = Path(installed[name].locate())
            if path.is_file():
                return path.resolve()
    for folder in directories:
        for name in names:
            path = folder / name
            if path.is_file():
                return path.resolve()
    return None


def _environment(binary: Path | None = None) -> dict[str, str]:
    """Locate native dependencies without importing PyTorch or changing the parent.

    Args:
        binary: Selected executable and its directory for native dependencies.

    Returns:
        Child environment with package libraries and user overrides.
    """
    env = os.environ.copy()
    env.setdefault("MORPHOPT_PYTHON", sys.executable)
    binary = binary or _executable()
    desktop = binary.stem == "morphopt-ui"
    libraries = [binary.parent]
    private = binary.parent if sys.platform == "win32" else binary.parent / "lib"
    if desktop and private.is_dir():
        libraries.append(private)
    prefix = Path(sys.prefix)
    directories = [prefix / folder for folder in ("Library/bin", "lib", "bin", "")]
    for name in ("torchfea", "cpgeo", "torch"):
        if name == "torch" and (override := env.get("LIBTORCH_ROOT")):
            root = Path(override).expanduser().resolve()
        else:
            spec = find_spec(name)
            if not spec or not spec.origin:
                continue
            root = Path(spec.origin).resolve().parent
        libraries.append(root if name == "torchfea" else root / "lib")
        if name == "torch":
            directories.insert(0, root / "lib")
        # Repaired wheels can place transitive dependencies beside the package.
        bundled = root.parent / f"{name}.libs"
        if bundled.is_dir():
            libraries.append(bundled)

    # CPGEO needs Gmsh before main(). TorchFEA also opens it by file name for CAD.
    for key, package, names in (
        ("TORCHFEA_GMSH_LIBRARY", "gmsh", _GMSH.get(sys.platform)),
        ("PYPARDISO_MKL_RT", "mkl", _MKL.get(sys.platform)),
    ):
        if (
            names
            and not env.get(key)
            and (path := _runtime_library(package, names, directories, private))
        ):
            env[key] = str(path)
        if (package == "gmsh" or sys.platform == "win32") and env.get(key):
            runtime = Path(env[key]).expanduser()
            if runtime.is_absolute():
                libraries.append(runtime.parent)

    if sys.platform == "win32":
        libraries.extend(
            folder
            for folder in (prefix / "Library/bin", prefix / "bin")
            if folder.is_dir()
        )
    # Windows DLL directory handles are local to the Python process. Pass the
    # search path to the child so the loader can resolve imports before main().
    search = {"win32": "PATH", "darwin": "DYLD_LIBRARY_PATH"}.get(
        sys.platform, "LD_LIBRARY_PATH"
    )
    paths = [str(path) for path in dict.fromkeys(libraries)]
    if desktop:
        # User scripts inherit the Python environment without the native loader overrides.
        env["MORPHOPT_SCRIPT_LIBRARY_PATH"] = os.environ.get(search, "")
    if previous := env.get(search):
        paths.append(previous)
    env[search] = os.pathsep.join(paths)
    return env


def open_ui(
    result_dir: str | Path | None = None, *, task: str | Path | None = None
) -> subprocess.Popen[bytes]:
    """Open a native MorphOpt window in a separate process.

    Args:
        result_dir: Optimization directory to view. Omit to open the task editor.
        task: Optional .morph task to edit. Mutually exclusive with result_dir.

    Returns:
        Running desktop process. Call wait() on it to block until the window closes.
    """
    args: list[str] = []
    if result_dir is not None:
        if task is not None:
            raise ValueError("Choose either result_dir or task")
        folder = Path(result_dir).expanduser().resolve(strict=True)
        if not folder.is_dir():
            raise NotADirectoryError(folder)
        args = ["--result", str(folder)]
    elif task is not None:
        source = Path(task).expanduser().resolve(strict=True)
        if not source.is_file():
            raise IsADirectoryError(source)
        args = [str(source)]
    binary = _executable(desktop=True)
    return subprocess.Popen([binary, *args], env=_environment(binary))


def main(*, desktop: bool = False) -> NoReturn:
    """Forward commands to the optimizer or desktop executable.

    Args:
        desktop: Launch the desktop entry point directly.

    Returns:
        Never returns. The launcher forwards the native exit status.
    """
    _launch(_executable(desktop=desktop))


def run_tui() -> NoReturn:
    """Start the terminal monitor and pass the engine runtime to any child processes."""
    path = os.environ.get("MORPHOPT_TUI_EXECUTABLE")
    program = "morphopt-tui.exe" if sys.platform == "win32" else "morphopt-tui"
    _launch(Path(path).expanduser().absolute() if path else Path(__file__).parent / "bin" / program)


def _launch(binary: Path) -> NoReturn:
    args = sys.argv[1:]
    env = _environment(binary)
    if sys.platform == "win32":
        # Let subprocess quote Windows arguments and wait for the native program.
        result = subprocess.run([binary, *args], env=env, check=False)
        # SystemExit expects a signed C long. Keep all 32 bits of Windows loader errors.
        code = result.returncode
        raise SystemExit(code if code < 2**31 else code - 2**32)
    os.execve(binary, [binary.name, *args], env)


def check(task: str | Path) -> None:
    """Check a task without running an optimization.

    Args:
        task: Path to a .morph file.

    Returns:
        None. The CLI prints the validated configuration.

    Raises:
        subprocess.CalledProcessError: Task validation failed.
    """
    binary = _executable()
    subprocess.run([binary, "check", task], env=_environment(binary), check=True)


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

    binary = _executable()
    command = [binary, *args]
    result = None
    with subprocess.Popen(
        command, env=_environment(binary), stdout=subprocess.PIPE, encoding="utf-8"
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
