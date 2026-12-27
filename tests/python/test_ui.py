"""Check the Python desktop API without starting a GUI or loading Qt in Python."""

import os
import runpy
import subprocess
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

from morphopt import cli, open_ui, gui


class DesktopLauncherTests(unittest.TestCase):
    """Verify process selection, path handling and desktop entry points."""

    def test_packaged_executable(self) -> None:
        """Choose the native desktop independently of the optimization executable."""
        with TemporaryDirectory() as temporary, patch.dict(os.environ, {}, clear=True):
            package = Path(temporary).resolve() / "morphopt"
            folder = package / "bin"
            folder.mkdir(parents=True)
            with patch.object(cli, "__file__", str(package / "cli.py")):
                for platform, suffix in (
                    ("linux", ""),
                    ("darwin", ""),
                    ("win32", ".exe"),
                ):
                    with (
                        self.subTest(platform=platform),
                        patch.object(sys, "platform", platform),
                    ):
                        kernel = folder / f"morphopt{suffix}"
                        desktop = folder / f"morphopt-ui{suffix}"
                        kernel.touch()
                        with self.assertRaisesRegex(
                            FileNotFoundError, "MORPHOPT_UI_EXECUTABLE"
                        ):
                            cli._executable(desktop=True)
                        desktop.touch()
                        self.assertEqual(cli._executable(desktop=True), desktop)
                        self.assertEqual(cli._executable(), kernel)
                        desktop.unlink()

    def test_open_ui(self) -> None:
        """Return the child immediately and preserve paths containing spaces and Unicode."""
        self.assertIs(gui.open_ui, open_ui)
        with TemporaryDirectory() as temporary:
            root = Path(temporary).resolve()
            binary = root / "user build/morphopt-ui"
            task = root / "弯曲 task.morph"
            task.touch()
            results = root / "完成的计算 1"
            results.mkdir()
            overrides = {
                "MORPHOPT_UI_EXECUTABLE": str(binary),
                "MORPHOPT_EXECUTABLE": str(root / "separate build/morphopt"),
            }
            with (
                patch.dict(os.environ, overrides),
                patch.object(
                    cli, "_environment", return_value=overrides
                ) as environment,
                patch.object(subprocess, "Popen") as launch,
            ):
                for kwargs, expected in (
                    ({}, []),
                    ({"task": task}, [str(task)]),
                    ({"result_dir": str(results)}, ["--result", str(results)]),
                ):
                    with self.subTest(arguments=kwargs):
                        environment.reset_mock()
                        launch.reset_mock()
                        process = open_ui(**kwargs)
                        self.assertIs(process, launch.return_value)
                        process.wait.assert_not_called()
                        environment.assert_called_once_with(binary)
                        launch.assert_called_once_with(
                            [binary, *expected], env=overrides
                        )
                self.assertIs(open_ui(results), launch.return_value)
                launch.assert_called_with(
                    [binary, "--result", str(results)], env=overrides
                )

    def test_invalid_targets(self) -> None:
        """Reject conflicting and invalid targets before creating a process."""
        with (
            TemporaryDirectory() as temporary,
            patch.object(subprocess, "Popen") as launch,
        ):
            folder = Path(temporary)
            task = folder / "task.morph"
            task.touch()
            with self.assertRaises(ValueError):
                open_ui(folder, task=task)
            with self.assertRaises(FileNotFoundError):
                open_ui(folder / "missing")
            with self.assertRaises(FileNotFoundError):
                open_ui(task=folder / "missing.morph")
            with self.assertRaises(NotADirectoryError):
                open_ui(task)
            with self.assertRaises(IsADirectoryError):
                open_ui(task=folder)
            launch.assert_not_called()

    def test_desktop_entry_points(self) -> None:
        """Forward arguments from the module and console script to the desktop binary."""
        args = ["--result", "my result", "--check"]
        desktop = Path("morphopt-ui")
        with (
            patch.object(sys, "argv", ["morphopt-ui", *args]),
            patch.object(cli, "_executable", return_value=desktop) as select,
            patch.object(cli, "_environment", return_value={}),
        ):
            with (
                patch.object(sys, "platform", "linux"),
                patch.object(os, "execve") as execute,
            ):
                runpy.run_module("morphopt.gui", run_name="__main__")
                select.assert_called_once_with(desktop=True)
                execute.assert_called_once_with(desktop, [desktop.name, *args], {})
            select.reset_mock()
            with (
                patch.object(sys, "platform", "win32"),
                patch.object(
                    subprocess, "run", return_value=subprocess.CompletedProcess([], 7)
                ) as launch,
                self.assertRaises(SystemExit) as status,
            ):
                gui.run_app()
            select.assert_called_once_with(desktop=True)
            launch.assert_called_once_with([desktop, *args], env={}, check=False)
            self.assertEqual(status.exception.code, 7)


if __name__ == "__main__":
    unittest.main()
