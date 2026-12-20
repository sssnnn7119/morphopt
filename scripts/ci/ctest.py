"""Run native tests with the installed launcher's runtime search paths."""

import subprocess
import sys

from morphopt.cli import _environment

subprocess.run(
    [
        "ctest",
        "--test-dir",
        "build/ci",
        "--output-on-failure",
        "--no-tests=error",
        *sys.argv[1:],
    ],
    env=_environment(),
    check=True,
)
