"""Build the platform executable shipped with the Python launcher."""

import os
import shlex
import subprocess
import sys
from pathlib import Path

from setuptools import Distribution, setup
from setuptools.command.bdist_wheel import bdist_wheel
from setuptools.command.build_ext import build_ext


class BinaryDistribution(Distribution):
    """Install the launcher and executable together in the platform library."""

    def has_ext_modules(self) -> bool:
        """Select the platform-specific installation directory.

        Returns:
            True because this distribution contains a native executable.
        """
        return True


class NativeCLI(build_ext):
    """Stage the CMake executable in a wheel or the editable source tree."""

    def _target(self, inplace: bool = False) -> Path:
        """Locate the executable staged for installation.

        Args:
            inplace: Build in the source package for editable installs.

        Returns:
            Absolute destination for the native CLI.
        """
        root = Path(__file__).parent / "python" if inplace else Path(self.build_lib)
        name = "morphopt.exe" if sys.platform == "win32" else "morphopt"
        return (root / "morphopt" / "bin" / name).resolve()

    def run(self) -> None:
        """Build the executable and the Python bindings from the same sources.

        Returns:
            None. Installs the CLI under morphopt/bin in the package.
        """
        target = self._target(self.editable_mode or self.inplace)
        target.parent.mkdir(parents=True, exist_ok=True)
        build = Path(
            os.environ.get("MORPHOPT_BUILD_DIRECTORY") or Path(self.build_temp) / "cli"
        ).resolve()
        arguments = [
            "cmake",
            "-S",
            str(Path(__file__).resolve().parent),
            "-B",
            str(build),
            "-DCMAKE_BUILD_TYPE=Release",
            "-DBUILD_TESTING=OFF",
            "-DMORPHOPT_PYTHON_PACKAGE=ON",
            f"-DPython3_EXECUTABLE={sys.executable}",
            f"-DCMAKE_INSTALL_BINDIR={target.parent.name}",
        ]
        for name in (
            "FETCHCONTENT_SOURCE_DIR_TORCHFEA",
            "FETCHCONTENT_SOURCE_DIR_CPGEO",
            "LIBTORCH_ROOT",
        ):
            if value := os.environ.get(name):
                arguments.append(f"-D{name}={Path(value).resolve().as_posix()}")
        if sys.platform == "darwin" and (
            target_os := os.environ.get("MACOSX_DEPLOYMENT_TARGET")
        ):
            arguments.append(f"-DCMAKE_OSX_DEPLOYMENT_TARGET={target_os}")
        arguments.extend(shlex.split(os.environ.get("CMAKE_ARGS", "")))
        subprocess.run(arguments, check=True)
        env = os.environ.copy()
        env.setdefault("CMAKE_BUILD_PARALLEL_LEVEL", "2")
        subprocess.run(
            [
                "cmake",
                "--build",
                str(build),
                "--config",
                "Release",
                "--target",
                "morphopt_python",
            ],
            env=env,
            check=True,
        )
        # Install into the package so CMake removes build-tree library paths.
        subprocess.run(
            [
                "cmake",
                "--install",
                str(build),
                "--config",
                "Release",
                "--component",
                "morphopt",
                "--prefix",
                str(target.parent.parent),
            ],
            check=True,
        )
        if not target.is_file():
            raise RuntimeError(f"CMake did not produce {target}")

    def get_outputs(self) -> list[str]:
        """List generated package files.

        Returns:
            The CLI path in the wheel staging directory.
        """
        return [str(self._target())]

    def get_output_mapping(self) -> dict[str, str]:
        """Map wheel files to their editable locations.

        Returns:
            The binary mapping for editable builds, otherwise an empty mapping.
        """
        if self.editable_mode or self.inplace:
            return {str(self._target()): str(self._target(True))}
        return {}


class CLIWheel(bdist_wheel):
    """The executable is platform-specific and independent of the CPython ABI."""

    def get_tag(self) -> tuple[str, str, str]:
        """Use a Python-independent binary tag.

        Returns:
            Python, ABI and platform tags for the wheel.
        """
        return "py3", "none", super().get_tag()[2]


setup(
    distclass=BinaryDistribution,
    cmdclass={"build_ext": NativeCLI, "bdist_wheel": CLIWheel},
)
