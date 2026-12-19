"""Configure a Release build of the tagged kernels, CLI and Python bindings."""

import platform
import struct
import subprocess
import sys
from pathlib import Path

arch = sys.argv[1]
machines = {"x64": {"x86_64", "amd64"}, "arm64": {"arm64"}}
if struct.calcsize("P") != 8 or platform.machine().lower() not in machines[arch]:
    raise SystemExit(f"Expected native {arch}, found {platform.machine()}")

build = Path("build").resolve()
deps = build / "deps"
qhull = next(
    (build / "qhull").rglob(
        "*qhullstatic_r.lib" if sys.platform == "win32" else "libqhullstatic_r.a"
    )
)
paths = {
    "Python3_EXECUTABLE": Path(sys.executable),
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
        "-DMORPHOPT_PYTHON_PACKAGE=ON",
        *(f"-D{key}={path.as_posix()}" for key, path in paths.items()),
    ],
    check=True,
)
