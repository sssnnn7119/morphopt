"""Check the installed distribution without importing from the source checkout."""

from importlib.metadata import distribution
from importlib.resources import files
from pathlib import Path
import shutil
import subprocess
import sys

import cpgeo
import morphopt
import torchfea
import torchfea_cad


def main() -> None:
    """Verify wheel resources, native dependencies and both UI entry points.

    Raises:
        AssertionError: An import resolves outside the installed wheel, a resource is
            missing, or the console entry point is absent.
        subprocess.CalledProcessError: A UI entry point cannot initialize and show help.
    """
    package = distribution("morphopt")
    installed = Path(package.locate_file("morphopt")).resolve()
    assert Path(morphopt.__file__).resolve().parent == installed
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
    for dependency in (torchfea, torchfea_cad, cpgeo):
        print(f"{dependency.__name__}: {dependency.__file__}")
    command = shutil.which("morphopt-ui")
    assert command is not None, "morphopt-ui was not installed"
    for arguments in ([command, "--help"], [sys.executable, "-I", "-m", "morphopt.ui", "--help"]):
        subprocess.run(arguments, check=True, timeout=60)
    print(f"MorphOpt {package.version}: installed wheel, UI resources and entry points verified")


if __name__ == "__main__":
    main()
