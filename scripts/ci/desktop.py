"""Build and exercise the standalone native desktop before installing the solver."""

import os
import shutil
import subprocess
import sys
from importlib.metadata import distribution
from pathlib import Path
from tempfile import TemporaryDirectory

build = Path(os.environ.get("MORPHOPT_BUILD_DIRECTORY", "build/desktop-only")).resolve()
sdk = Path(os.environ["MORPHOPT_UI_SDK"]).resolve()
geometry = distribution("cpgeo").locate_file("cpgeo").resolve()

subprocess.run(
    [
        "cmake",
        "-S",
        ".",
        "-B",
        build,
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_TESTING=ON",
        "-DMORPHOPT_BUILD_KERNEL=OFF",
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

destination = Path("build/standalone-dist").resolve()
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
        str(destination / ("MorphOpt-UI-" + sys.argv[1])),
        "zip" if os.name == "nt" else "gztar",
        root_dir=temporary,
        base_dir=prefix.name,
    )
    print("Checked standalone desktop", archive)
