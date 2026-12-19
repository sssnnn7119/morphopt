"""Exercise the Python launcher against the native MorphOpt executable."""

import csv
import json
import subprocess
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from morphopt import check, resume, run

EXAMPLE = Path(__file__).resolve().parents[2] / "example" / "03_bending_actuator.morph"


class LauncherTests(unittest.TestCase):
    """Check command forwarding and native result paths."""

    def test_check(self) -> None:
        """Check the module entry point and the Python error contract.

        Returns:
            None. Verifies the native task label and failure status.
        """
        module = [sys.executable, "-m", "morphopt"]
        help_text = subprocess.check_output([*module, "--help"], text=True)
        self.assertIn("--solver-devices", help_text)
        command = [*module, "check"]
        result = subprocess.run(
            [*command, EXAMPLE], capture_output=True, text=True, check=True
        )
        self.assertIn(f"Task: {EXAMPLE.stem}", result.stdout)
        self.assertIsNone(check(EXAMPLE))
        with TemporaryDirectory() as directory:
            missing = Path(directory) / "missing task.morph"
            result = subprocess.run(
                [*command, missing], capture_output=True, text=True, check=False
            )
            self.assertEqual(result.returncode, 1)
            self.assertIn(str(missing), result.stderr)
            with self.assertRaises(subprocess.CalledProcessError) as failure:
                check(missing)
            self.assertEqual(failure.exception.returncode, result.returncode)

    def test_run_and_resume(self) -> None:
        """Run a coarse CPU solve and branch from its first checkpoint.

        Returns:
            None. Verifies path handling, worker selection and independent histories.
        """
        task = json.loads(EXAMPLE.read_text(encoding="utf-8"))
        nodes = {node["kind"]: node for node in task["root"]["children"]}
        part = nodes["geometry"]["children"][0]
        part["params"]["fea_seed_size"] = 2
        for child in part["children"]:
            if child["kind"] == "surface":
                child["params"]["seed_size"] = 2
        nodes["updater"]["params"]["geometry"][0]["max_step_iter"] = 3

        with TemporaryDirectory() as directory:
            source = Path(directory) / "bending task.morph"
            source.write_text(json.dumps(task), encoding="utf-8")
            output = Path(directory) / "test runs"
            original = run(source, device="cpu", iterations=1, output=output)
            self.assertEqual(original.parent, output)
            history = original / "log/history_record.csv"
            first = history.read_bytes()
            branch = resume(
                original,
                device="cpu",
                solver_devices=["cpu", "cpu"],
                iterations=1,
                start_step=2,
                keep_original=True,
            )
            self.assertNotEqual(branch, original)
            self.assertEqual(branch.parent, output)
            self.assertEqual(history.read_bytes(), first)
            log = (branch / "log/morphopt.log").read_text(encoding="utf-8")
            self.assertIn('solver devices: ["cpu","cpu"]', log)
            with (branch / "log/history_record.csv").open(encoding="utf-8") as stream:
                self.assertEqual(
                    [row["iteration"] for row in csv.DictReader(stream)], ["1", "2"]
                )


if __name__ == "__main__":
    unittest.main()
