"""Smoke-test the installed wheel without running an optimization."""

import os
import shutil
import subprocess
import sys
from importlib.metadata import distribution
from importlib.resources import files
from pathlib import Path
from unittest.mock import patch

import cpgeo
import morphopt
import torchfea
from morphopt.cli import _executable
from morphopt.ui.app import create_application


def main() -> None:
    """Check the installed package, console scripts and desktop task loader."""
    os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
    os.environ.setdefault("PYVISTA_OFF_SCREEN", "true")
    package = distribution("morphopt")
    installed = Path(package.locate_file("morphopt")).resolve()
    assert Path(morphopt.__file__).resolve().parent == installed
    assert _executable().parent == installed / "bin"
    assert (installed / "py.typed").is_file()
    assert not (installed / "_vendor").exists()
    for dependency in (cpgeo, torchfea):
        name = dependency.__name__
        assert f"{name}=={distribution(name).version}" in package.requires
        root = Path(dependency.__file__).resolve().parent
        assert not root.is_relative_to(installed)
        assert (root / "include" / f"{name}.hpp").is_file()
    # Verify the shipped executable independently of any Python library search path.
    command = {
        "win32": ["dumpbin", "/DEPENDENTS"],
        "darwin": ["otool", "-L"],
        "linux": ["readelf", "-d"],
    }[sys.platform]
    imports = subprocess.check_output(
        [*command, _executable()], errors="replace"
    ).lower()
    assert "torchfea" in imports and "cpgeo" in imports, imports
    if sys.platform == "linux":
        assert "(rpath)" not in imports and "(runpath)" not in imports, imports
    elif sys.platform == "darwin":
        commands = subprocess.check_output(["otool", "-l", _executable()], text=True)
        assert "cmd LC_RPATH" not in commands

    ui = files("morphopt.ui")
    for relative in (
        "assets/morphopt.svg",
        "locales/en-US.json",
        "locales/zh-CN.json",
        "theme/styles/base.qss",
        "theme/styles/controls.qss",
        "theme/styles/inputs.qss",
    ):
        assert ui.joinpath(relative).read_text(encoding="utf-8").strip(), relative

    task = (
        Path(__file__).resolve().parents[2] / "example/03_bending_actuator_python.morph"
    )
    for name, args in (("morphopt", ["check", task]), ("morphopt-ui", ["--help"])):
        command = shutil.which(name)
        assert command is not None, f"{name} was not installed"
        subprocess.run([command, *args], check=True, timeout=60)

    app = create_application(["morphopt-ui"])
    from morphopt.ui.mainwindow import MainWindow
    from PySide6.QtWidgets import QMessageBox

    window = MainWindow()
    try:
        window.show()
        assert window.load_definition(task)
        app.processEvents()
        assert window.isVisible()
        assert window.current_problem().label == task.stem
    finally:
        with patch.object(
            QMessageBox, "question", return_value=QMessageBox.StandardButton.Yes
        ):
            window.close()
    print(f"MorphOpt {package.version} wheel, CLI and desktop task loader verified")


if __name__ == "__main__":
    main()
