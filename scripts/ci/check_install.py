"""Verify the installed executables before adding test-only dependencies."""

import os
import shutil
import subprocess
import sys
from importlib.metadata import distribution
from pathlib import Path

import cpgeo
import morphopt
import torchfea
from packaging.requirements import Requirement
from morphopt.cli import _environment, _executable


def linkage_report(binary: Path) -> str:
    """Read native linkage information without the executable path in tool headers."""
    command = {
        "win32": ["dumpbin", "/DEPENDENTS"],
        "darwin": ["otool", "-L"],
        "linux": ["readelf", "-d"],
    }[sys.platform]
    report = subprocess.check_output([*command, binary], errors="replace").lower()
    # A wheel installation path can contain "python3" even for a standalone binary.
    if sys.platform == "darwin":
        return "\n".join(line for line in report.splitlines() if not line.endswith(":"))
    if sys.platform == "win32":
        return "\n".join(line for line in report.splitlines() if line.endswith(".dll"))
    return report


def check_linkage(engine: Path, desktop: Path) -> None:
    """Check the shipped binaries independently of the launcher's library paths."""
    imports = linkage_report(engine)
    assert "torchfea" in imports and "cpgeo" in imports, imports
    if sys.platform == "linux":
        assert "(rpath)" not in imports and "(runpath)" not in imports, imports
    elif sys.platform == "darwin":
        commands = subprocess.check_output(["otool", "-l", engine], text=True)
        assert "cmd LC_RPATH" not in commands

    # The desktop links Qt and VTK statically. The CLI must remain GUI-free.
    gui = linkage_report(desktop)
    for library in ("torch", "libc10.", "c10.dll", "libpython", "python3", "python.framework", "cuda"):
        assert library not in gui, f"Unexpected desktop dependency {library}:\n{gui}"
    for library in ("qt6", "qtcore.framework", "qtwidgets.framework", "vtk"):
        assert library not in gui, f"Unexpected desktop dependency {library}:\n{gui}"
        assert library not in imports, imports


def check_desktop(engine: Path, desktop: Path) -> None:
    """Open a Python-objective task and a real CPU checkpoint with the wheel."""
    root = Path(__file__).resolve().parents[2]
    examples = root / "example"
    task = examples / "03_bending_actuator_python.morph"
    cli = shutil.which("morphopt")
    ui = shutil.which("morphopt-ui")
    terminal = shutil.which("morphopt-tui")
    assert cli and ui and terminal, "Missing MorphOpt console scripts"
    assert task.stem in subprocess.check_output(
        [terminal, "--snapshot", task], timeout=15, encoding="utf-8"
    )
    subprocess.run([cli, "check", task], check=True, timeout=60)
    loaded = subprocess.check_output(
        [ui, "--check", task], encoding="utf-8", timeout=60
    )
    assert f"Task: {task.stem}" in loaded, loaded

    # Run the same end-to-end checks against the installed binaries as in CTest.
    subprocess.run(
        [
            sys.executable,
            "-I",
            root / "tests/gui/application/launch.py",
            desktop,
            engine,
            examples,
        ],
        env=_environment(),
        check=True,
        timeout=240,
    )


def main() -> None:
    """Check the installed package, SDKs, command-line tools and desktop."""
    os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
    package = distribution("morphopt")
    installed = Path(package.locate_file("morphopt")).resolve()
    assert Path(morphopt.__file__).resolve().parent == installed
    engine = _executable()
    desktop = _executable(desktop=True)
    assert engine.parent == desktop.parent == installed / "bin"
    assert engine != desktop
    assert (installed / "py.typed").is_file()
    assert not (installed / "_vendor").exists()
    assert not (installed / "postprocess").exists()
    requirements = {}
    for value in package.requires or ():
        requirement = Requirement(value)
        requirements[requirement.name.lower().replace("_", "-")] = requirement
    for name in ("gmsh", "cpgeo", "torchfea"):
        requirement = requirements[name]
        assert distribution(name).version in requirement.specifier, (
            f"Installed {name} {distribution(name).version} does not satisfy "
            f"MorphOpt requirement {requirement}"
        )
    library = Path(_environment(engine)["TORCHFEA_GMSH_LIBRARY"])
    assert library.is_file() and library.is_relative_to(installed / "bin"), library
    for dependency in (cpgeo, torchfea):
        name = dependency.__name__
        root = Path(dependency.__file__).resolve().parent
        assert not root.is_relative_to(installed)
        assert (root / "include" / f"{name}.hpp").is_file()
    check_linkage(engine, desktop)
    subprocess.run(
        [sys.executable, "-I", Path(__file__).with_name("portable.py"), desktop.parent],
        check=True,
    )
    check_desktop(engine, desktop)
    print(f"MorphOpt {package.version} wheel, CLI and native desktop verified")


if __name__ == "__main__":
    main()
