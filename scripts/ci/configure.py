"""Configure the CLI, desktop and tests with the SDKs used by the release wheel."""

import os
import platform
import struct
import subprocess
import sys
import tomllib
from pathlib import Path

arch = sys.argv[1]
machines = {"x64": {"x86_64", "amd64"}, "arm64": {"arm64"}}
if struct.calcsize("P") != 8 or platform.machine().lower() not in machines[arch]:
    raise SystemExit(f"Expected native {arch}, found {platform.machine()}")

# The SDK wheels provide the C++ headers, CMake targets and shared libraries.
requirements = tomllib.loads(Path("pyproject.toml").read_text(encoding="utf-8"))[
    "build-system"
]["requires"]
subprocess.run(
    [sys.executable, "-m", "pip", "install", "--only-binary=:all:", *requirements],
    check=True,
)

build = Path("build").resolve()
deps = build / "deps"
qhull = next(
    (build / "qhull").rglob(
        "*qhullstatic_r.lib" if sys.platform == "win32" else "libqhullstatic_r.a"
    )
)
paths = {
    "Python3_EXECUTABLE": Path(sys.executable),
    "MORPHOPT_UI_SDK": Path(os.environ["MORPHOPT_UI_SDK"]).resolve(),
    "MORPHOPT_QHULL_INCLUDE": deps / "qhull/src",
    "MORPHOPT_QHULL": qhull,
    "MORPHOPT_TEST_PYTHON": Path(sys.executable),
}
subprocess.run(
    [
        "cmake",
        "-S",
        ".",
        "-B",
        "build/ci",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_TESTING=ON",
        # Reuse the standalone desktop build, which explicitly disabled the kernel.
        "-DMORPHOPT_BUILD_KERNEL=ON",
        "-DMORPHOPT_BUILD_UI=ON",
        "-DMORPHOPT_STATIC_UI=ON",
        *(f"-D{key}={path.as_posix()}" for key, path in paths.items()),
    ],
    check=True,
)
