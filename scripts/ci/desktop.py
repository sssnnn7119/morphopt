"""Build, test and package the standalone native desktop."""

import argparse
import os
import platform
import shutil
import subprocess
import sys
from importlib.util import find_spec
from pathlib import Path
from tempfile import TemporaryDirectory

system = {"darwin": "macos", "win32": "windows"}.get(sys.platform, sys.platform)
machine = platform.machine().lower().replace("amd64", "x86_64")
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument(
    "label", nargs="?", default=f"{system}-{machine}", help="Archive name suffix"
)
args = parser.parse_args()

root = Path(__file__).resolve().parents[2]
build = Path(
    os.getenv("MORPHOPT_BUILD_DIRECTORY") or root / "build/desktop-only"
).resolve()
sdk = Path(os.getenv("MORPHOPT_UI_SDK") or root / "build/desktop-sdk/install").resolve()
os.environ.setdefault("CMAKE_BUILD_PARALLEL_LEVEL", "4")

# Editable installs keep the SDK next to the package source.
cpgeo = find_spec("cpgeo")
if not cpgeo or not cpgeo.origin:
    parser.error(f"Install cpgeo in the environment used by {sys.executable}")
geometry = Path(cpgeo.origin).resolve().parent

subprocess.run(
    [
        "cmake",
        "-S",
        root,
        "-B",
        build,
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_TESTING=ON",
        "-DMORPHOPT_BUILD_KERNEL=OFF",
        "-DMORPHOPT_BUILD_TUI=ON",
        "-DMORPHOPT_STATIC_UI=ON",
        f"-DMORPHOPT_UI_SDK={sdk.as_posix()}",
        f"-DPython3_EXECUTABLE={sys.executable}",
        f"-DCMAKE_PREFIX_PATH={geometry.as_posix()}",
    ],
    check=True,
)
subprocess.run(["cmake", "--build", build, "--config", "Release"], check=True)
subprocess.run(
    [
        "ctest",
        "--test-dir",
        build,
        "-C",
        "Release",
        "--no-tests=error",
        "--output-on-failure",
    ],
    check=True,
)

destination = root / "build/standalone-dist"
destination.mkdir(parents=True, exist_ok=True)
with TemporaryDirectory(prefix="MorphOpt desktop ") as temporary:
    prefix = Path(temporary) / "MorphOpt"
    subprocess.run(
        ["cmake", "--install", build, "--config", "Release", "--prefix", prefix],
        check=True,
    )
    folder = prefix / "bin"
    suffix = ".exe" if os.name == "nt" else ""
    assert not (folder / ("morphopt" + suffix)).exists()
    subprocess.run(
        [sys.executable, "-I", Path(__file__).with_name("portable.py"), folder],
        check=True,
    )
    archive = shutil.make_archive(
        str(destination / ("MorphOpt-UI-" + args.label)),
        "zip" if os.name == "nt" else "gztar",
        root_dir=temporary,
        base_dir=prefix.name,
    )
    print("Checked standalone desktop", archive)
