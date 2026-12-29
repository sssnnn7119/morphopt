"""Build the native programs shipped with the Python launcher."""

import os
import shlex
import subprocess
import sys
from pathlib import Path

from setuptools import Distribution, setup
from setuptools.command.bdist_wheel import bdist_wheel
from setuptools.command.build_ext import build_ext


class BinaryDistribution(Distribution):
    """Install the launcher and native binaries together in the platform library."""

    def has_ext_modules(self) -> bool:
        """Select the platform-specific installation directory.

        Returns:
            True because this distribution contains native programs.
        """
        return True


class NativePrograms(build_ext):
    """Stage the CMake executables in a wheel or the editable source tree."""

    def _targets(self, inplace: bool = False) -> list[Path]:
        """Find the binaries in the build tree or the editable source package.

        Args:
            inplace: Use the source package for editable installs.

        Returns:
            Absolute paths to the optimization engine, desktop app and encoder.
        """
        root = Path(__file__).parent / "python" if inplace else Path(self.build_lib)
        folder = (root / "morphopt" / "bin").resolve()
        suffix = ".exe" if sys.platform == "win32" else ""
        return [
            folder / (name + suffix) for name in ("morphopt", "morphopt-ui", "morphopt-tui", "ffmpeg")
        ]

    def run(self) -> None:
        """Install the optimizer and the native desktop in the Python package."""
        editable = self.editable_mode or self.inplace
        targets = self._targets(editable)
        folder = targets[0].parent
        folder.mkdir(parents=True, exist_ok=True)
        build = Path(
            os.environ.get("MORPHOPT_BUILD_DIRECTORY")
            or Path(self.build_temp) / "native"
        ).resolve()
        arguments = [
            "cmake",
            "-S",
            str(Path(__file__).resolve().parent),
            "-B",
            str(build),
            "-DCMAKE_BUILD_TYPE=Release",
            "-DBUILD_TESTING=OFF",
            "-DMORPHOPT_BUILD_UI=ON",
            "-DMORPHOPT_BUILD_TUI=ON",
            "-DMORPHOPT_STATIC_UI=ON",
            f"-DPython3_EXECUTABLE={sys.executable}",
            f"-DCMAKE_INSTALL_BINDIR={folder.name}",
        ]
        # Editable builds use temporary staging directories. Keep the expensive SDK
        # in the checkout so changes to MorphOpt only rebuild its own targets.
        if editable and not os.environ.get("MORPHOPT_UI_SDK"):
            sdk = Path(__file__).resolve().parent / "build" / "desktop-sdk" / "install"
            arguments.append(f"-DMORPHOPT_UI_SDK={sdk.as_posix()}")
        for name in (
            "TorchFEA_DIR",
            "cpgeo_DIR",
            "LIBTORCH_ROOT",
            "MORPHOPT_UI_SDK",
            "MORPHOPT_GMSH_LIBRARY",
            "MORPHOPT_FFMPEG_EXECUTABLE",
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
                "morphopt_package",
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
                str(folder.parent),
            ],
            check=True,
        )
        for target in targets:
            if not target.is_file():
                raise RuntimeError(f"CMake did not produce {target}")

    def get_outputs(self) -> list[str]:
        """List generated package files.

        Returns:
            The binary paths in the wheel staging directory.
        """
        return [str(path) for path in self._targets()]

    def get_output_mapping(self) -> dict[str, str]:
        """Map wheel files to their editable locations.

        Returns:
            The binary mapping for editable builds, otherwise an empty mapping.
        """
        if self.editable_mode or self.inplace:
            return dict(
                zip(self.get_outputs(), map(str, self._targets(True)), strict=True)
            )
        return {}


class NativeWheel(bdist_wheel):
    """The binaries are platform-specific and independent of the CPython ABI."""

    def get_tag(self) -> tuple[str, str, str]:
        """Use a Python-independent binary tag.

        Returns:
            Python, ABI and platform tags for the wheel.
        """
        return "py3", "none", super().get_tag()[2]


setup(
    distclass=BinaryDistribution,
    options={"build": {"build_base": "build/python"}},
    cmdclass={"build_ext": NativePrograms, "bdist_wheel": NativeWheel},
)
