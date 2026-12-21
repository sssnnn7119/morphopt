"""Resume a compiled C++ task using only its archived executable and settings."""

import csv
import math
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

if __name__ == "__main__":
    with TemporaryDirectory() as folder:
        subprocess.run(
            [
                sys.argv[1],
                "run",
                "--device",
                "cpu",
                "--iterations",
                "1",
                "--output",
                folder,
            ],
            check=True,
        )
        (root,) = Path(folder).glob("03_bending_actuator_T*")
        scripts = root / "scripts"
        executable = "morphopt.exe" if sys.platform == "win32" else "morphopt"
        assert (scripts / "native_task.txt").read_text(
            encoding="utf-8"
        ).splitlines() == ["03_bending_actuator"]
        assert not list(scripts.glob("*.morph"))
        history = root / "log/history_record.csv"
        previous = history.read_bytes()
        # Solver placement is selected after loading the device-independent task.
        subprocess.run(
            [
                scripts / "morphopt" / executable,
                "resume",
                root,
                "--device",
                "cpu",
                "--solver-devices",
                "cpu,cpu",
                "--iterations",
                "1",
            ],
            cwd=folder,
            check=True,
        )
        assert history.read_bytes().startswith(previous)
        assert 'solver devices: ["cpu","cpu"]' in (root / "log/morphopt.log").read_text(
            encoding="utf-8"
        )
        rows = list(csv.DictReader(history.read_text(encoding="utf-8").splitlines()))
        assert [row["iteration"] for row in rows] == ["1", "2"]
        assert all(math.isfinite(float(row["objective"])) for row in rows)
        assert (root / "log/geometry/actuator/Surface-0_iter-2.cpgeo").is_file()
