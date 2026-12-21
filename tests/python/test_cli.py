"""Exercise the Python launcher against the native MorphOpt executable."""

import csv
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import patch

from morphopt import check, cli, resume, run

EXAMPLE = Path(__file__).resolve().parents[2] / "example" / "03_bending_actuator.morph"


class RuntimeTests(unittest.TestCase):
    """Verify platform-specific binary discovery and child library precedence."""

    def test_windows_entry_point(self) -> None:
        """Ignore unrelated builds and let an explicit path override the package."""
        with (
            TemporaryDirectory() as directory,
            patch.object(sys, "platform", "win32"),
            patch.dict(os.environ, {}, clear=True),
        ):
            root = Path(directory).resolve()
            package = root / "python/morphopt"
            build = root / "build/Release/morphopt.exe"
            bundled = package / "bin/morphopt.exe"
            build.parent.mkdir(parents=True)
            build.touch()
            with patch.object(cli, "__file__", str(package / "cli.py")):
                with self.assertRaisesRegex(FileNotFoundError, "MORPHOPT_EXECUTABLE"):
                    cli._executable()
                bundled.parent.mkdir(parents=True)
                bundled.touch()
                self.assertEqual(cli._executable(), bundled)
                override = root / "custom build/Release/morphopt.exe"
                os.environ["MORPHOPT_EXECUTABLE"] = str(override)
                self.assertEqual(cli._executable(), override)

                args = ["check", str(root / "中文 test.morph")]
                with (
                    patch.object(sys, "argv", ["morphopt", *args]),
                    patch.object(cli, "_environment", return_value={}),
                    patch.object(
                        subprocess,
                        "run",
                        return_value=subprocess.CompletedProcess([], 7),
                    ) as launch,
                    self.assertRaises(SystemExit) as exit_status,
                ):
                    cli.main()
                launch.assert_called_once_with([override, *args], env={}, check=False)
                self.assertEqual(exit_status.exception.code, 7)

    def test_windows_loader_error(self) -> None:
        """Preserve STATUS_DLL_NOT_FOUND through the Windows console entry point."""
        with (
            patch.object(sys, "platform", "win32"),
            patch.object(cli, "_executable", return_value=Path("morphopt.exe")),
            patch.object(cli, "_environment", return_value={}),
            patch.object(
                subprocess,
                "run",
                return_value=subprocess.CompletedProcess([], 0xC0000135),
            ),
            self.assertRaises(SystemExit) as exit_status,
        ):
            cli.main()
        self.assertEqual(exit_status.exception.code, -1073741515)

    def test_runtime_search(self) -> None:
        """Find wheel libraries, Conda MKL and packaged dependencies before inherited paths."""
        for platform, search, gmsh_name, mkl_name in (
            ("linux", "LD_LIBRARY_PATH", "libgmsh.so.4.15", "libmkl_rt.so.3"),
            ("win32", "PATH", "gmsh-4.15.dll", "mkl_rt.2.dll"),
            ("darwin", "DYLD_LIBRARY_PATH", "libgmsh.4.15.dylib", None),
        ):
            with self.subTest(platform=platform), TemporaryDirectory() as directory:
                root = Path(directory).resolve()
                binary = (
                    root
                    / "morphopt/bin"
                    / ("morphopt.exe" if platform == "win32" else "morphopt")
                )
                gmsh = root / "wheel" / gmsh_name
                gmsh.parent.mkdir()
                gmsh.touch()
                entries = {
                    "gmsh": [SimpleNamespace(name=gmsh_name, locate=gmsh.resolve)]
                }
                torch = root / "user packages/torch"
                for name in ("torchfea", "cpgeo", "torch"):
                    (torch.parent / f"{name}.libs").mkdir(parents=True)
                if mkl_name:
                    mkl = (
                        root
                        / ("Library/bin" if platform == "win32" else "lib")
                        / mkl_name
                    )
                    mkl.parent.mkdir(parents=True)
                    mkl.touch()
                    entries["mkl"] = []

                specs = {
                    name: SimpleNamespace(origin=torch.parent / name / "__init__.py")
                    for name in ("torch", "torchfea", "cpgeo")
                }

                with (
                    patch.object(sys, "platform", platform),
                    patch.object(sys, "prefix", str(root)),
                    patch.dict(os.environ, {search: "inherited"}, clear=True),
                    patch.object(cli, "find_spec", side_effect=specs.__getitem__),
                    patch.object(
                        cli.metadata, "files", side_effect=entries.__getitem__
                    ),
                ):
                    env = cli._environment(binary)
                    self.assertEqual(os.environ[search], "inherited")
                    self.assertNotIn("MORPHOPT_PYTHON", os.environ)
                self.assertEqual(env["MORPHOPT_PYTHON"], sys.executable)
                self.assertEqual(env["TORCHFEA_GMSH_LIBRARY"], str(gmsh))
                expected = [
                    binary.parent,
                    torch.parent / "torchfea",
                    torch.parent / "torchfea.libs",
                    torch.parent / "cpgeo/lib",
                    torch.parent / "cpgeo.libs",
                    torch / "lib",
                    torch.parent / "torch.libs",
                    gmsh.parent,
                ]
                if mkl_name:
                    self.assertEqual(env["PYPARDISO_MKL_RT"], str(mkl))
                else:
                    self.assertNotIn("PYPARDISO_MKL_RT", env)
                if platform == "win32":
                    expected.append(mkl.parent)
                self.assertEqual(
                    env[search].split(os.pathsep), [*map(str, expected), "inherited"]
                )

    def test_gmsh_runtime_precedence(self) -> None:
        """Resolve SDK and explicit Gmsh paths before launch, keeping the desktop portable."""
        for platform, search, name in (
            ("linux", "LD_LIBRARY_PATH", "libgmsh.so.4.15"),
            ("win32", "PATH", "gmsh-4.15.dll"),
            ("darwin", "DYLD_LIBRARY_PATH", "libgmsh.4.15.dylib"),
        ):
            with (
                self.subTest(platform=platform),
                TemporaryDirectory() as directory,
                patch.object(sys, "platform", platform),
                patch.dict(os.environ, {"PYPARDISO_MKL_RT": "mkl"}, clear=True),
                patch.object(cli, "find_spec", return_value=None),
                patch.object(cli.metadata, "files", side_effect=AssertionError),
            ):
                root = Path(directory).resolve()
                sdk = root / "Gmsh SDK"
                runtime = sdk / ("bin" if platform == "win32" else "lib") / name
                explicit = root / "external" / name
                folder = root / "bin"
                bundled = (
                    folder / name if platform == "win32" else folder / "lib" / name
                )
                for path in (runtime, explicit, bundled):
                    path.parent.mkdir(parents=True)
                    path.touch()
                env = cli._environment(folder / "morphopt")
                self.assertEqual(env["TORCHFEA_GMSH_LIBRARY"], str(bundled))
                self.assertIn(str(bundled.parent), env[search].split(os.pathsep))

                os.environ["GMSH_ROOT"] = str(sdk)
                env = cli._environment(folder / "morphopt")
                self.assertEqual(env["TORCHFEA_GMSH_LIBRARY"], str(runtime))
                self.assertIn(str(runtime.parent), env[search].split(os.pathsep))

                os.environ["TORCHFEA_GMSH_LIBRARY"] = str(explicit)
                env = cli._environment(folder / "morphopt")
                self.assertEqual(env["TORCHFEA_GMSH_LIBRARY"], str(explicit))
                paths = env[search].split(os.pathsep)
                self.assertIn(str(explicit.parent), paths)
                self.assertNotIn(str(runtime.parent), paths)

                paths = cli._environment(folder / "morphopt-ui")[search].split(
                    os.pathsep
                )
                self.assertLess(
                    paths.index(str(bundled.parent)), paths.index(str(explicit.parent))
                )

    def test_runtime_overrides(self) -> None:
        """Keep explicit runtime paths even when a library is missing."""
        with TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            overrides = {
                "PYPARDISO_MKL_RT": str(root / "custom/mkl_rt.dll"),
                "LIBTORCH_ROOT": str(root / "standalone SDK"),
                "GMSH_ROOT": str(root / "gmsh"),
                "MORPHOPT_PYTHON": "custom-python",
            }
            with (
                patch.object(sys, "platform", "win32"),
                patch.dict(os.environ, overrides, clear=True),
                patch.object(cli, "find_spec", return_value=None) as find_spec,
                patch.object(cli.metadata, "files", side_effect=AssertionError),
            ):
                env = cli._environment(root / "bin/morphopt.exe")
            self.assertEqual(
                [call.args[0] for call in find_spec.call_args_list],
                ["torchfea", "cpgeo"],
            )
            self.assertNotIn("TORCHFEA_GMSH_LIBRARY", env)
            for key, value in overrides.items():
                self.assertEqual(env[key], value)
            self.assertIn(
                str(root / "standalone SDK/lib"), env["PATH"].split(os.pathsep)
            )


class LauncherTests(unittest.TestCase):
    """Check command forwarding and native result paths."""

    def test_check(self) -> None:
        """Check the module entry point and the Python error contract.

        Returns:
            None. Verifies the native task label and failure status.
        """
        module = [sys.executable, "-m", "morphopt"]
        help_text = subprocess.check_output([*module, "--help"], encoding="utf-8")
        self.assertIn("--solver-devices", help_text)
        command = [*module, "check"]
        result = subprocess.run(
            [*command, EXAMPLE], capture_output=True, encoding="utf-8", check=True
        )
        self.assertIn(f"Task: {EXAMPLE.stem}", result.stdout)
        self.assertIsNone(check(EXAMPLE))
        with TemporaryDirectory() as directory:
            missing = Path(directory) / "missing task.morph"
            result = subprocess.run(
                [*command, missing], capture_output=True, encoding="utf-8", check=False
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
            output = Path(directory).resolve() / "test runs"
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
            self.assertNotIn("\x00", log)
            self.assertRegex(log, r"^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2},\d{3} \| ")
            self.assertIn('solver devices: ["cpu","cpu"]', log)
            with (branch / "log/history_record.csv").open(encoding="utf-8") as stream:
                self.assertEqual(
                    [row["iteration"] for row in csv.DictReader(stream)], ["1", "2"]
                )


if __name__ == "__main__":
    unittest.main()
