"""Open a real task and its completed CPU run through the native desktop CLI."""

import json
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def _trace_crash(args: tuple[str | Path, ...], root: Path, env: dict[str, str]) -> None:
    """Replay a macOS kernel crash before removing the temporary task."""
    # macOS strips DYLD_* when launching the system debugger.
    search = shlex.quote("DYLD_LIBRARY_PATH=" + env.get("DYLD_LIBRARY_PATH", ""))
    try:
        subprocess.run(
            [
                "lldb", "--batch",
                "-o", "settings set target.disable-aslr false",
                "-o", f"settings set target.env-vars {search}",
                "-o", "run",
                "-k", "thread backtrace -c 32 all",
                "--", *args,
            ],
            cwd=root,
            env=env,
            timeout=90,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        print(f"LLDB replay failed: {error}", file=sys.stderr)


def main(
    desktop: Path, kernel: Path, examples: Path, shell: Path | None = None
) -> None:
    """Check the task editor and result workspace with the offscreen Qt platform.

    Args:
        desktop: Native morphopt-ui executable.
        kernel: Native optimization executable.
        examples: Directory containing the bending task.
        shell: Optional Qt integration test for the live desktop controls.

    Returns:
        None. Unexpected exit codes and workspace descriptions fail the test.
    """
    with TemporaryDirectory(prefix="MorphOpt desktop ") as temporary:
        root = Path(temporary).resolve()
        env = dict(
            os.environ,
            QT_QPA_PLATFORM="offscreen",
            XDG_CONFIG_HOME=str(root / "config"),
            MORPHOPT_EXECUTABLE=str(kernel),
        )
        env.setdefault("OMP_NUM_THREADS", "3")
        env.setdefault("MKL_NUM_THREADS", "3")

        def invoke(*args: str | Path, status: int = 0) -> str:
            process = subprocess.run(
                args,
                cwd=root,
                env=env,
                timeout=120,
                check=False,
                capture_output=True,
                encoding="utf-8",
                errors="replace",
            )
            if process.returncode != status:
                if sys.platform == "darwin" and process.returncode < 0 and args[0] == kernel:
                    _trace_crash(args, root, env)
                raise AssertionError(
                    f"{args!r} returned {process.returncode}, expected {status}\n"
                    f"{process.stdout}\n{process.stderr}"
                )
            return process.stdout.strip()

        task = json.loads(
            (examples / "03_bending_actuator.morph").read_text(encoding="utf-8")
        )
        nodes = {node["kind"]: node for node in task["root"]["children"]}
        part = nodes["geometry"]["children"][0]
        part["params"]["fea_seed_size"] = 2
        for child in part["children"]:
            if child["kind"] == "surface":
                child["params"]["seed_size"] = 2
        nodes["updater"]["params"]["geometry"][0]["max_step_iter"] = 3
        source = root / "bending task.morph"
        source.write_text(json.dumps(task), encoding="utf-8")
        assert "--result" in invoke(desktop, "--help")
        assert invoke(desktop, "--check").startswith("Task: ")
        assert invoke(desktop, source, "--check") == f"Task: {task['label']}"
        invoke(desktop, "--check", root / "missing.morph", status=1)
        invoke(desktop, "--check", "--result", root, status=1)
        invoke(desktop, "--check", "--result", root, source, status=2)

        if shell:
            invoke(shell, source, root)

        output = root / "saved runs"
        invoke(
            kernel,
            "run",
            source,
            "--device",
            "cpu",
            "--iterations",
            "1",
            "--output",
            output,
        )
        [result] = [path for path in output.iterdir() if path.is_dir()]
        assert (result / "log/views/iteration_000001.vtm").is_file()
        shortcut = result / "Open MorphOpt.desktop"
        assert shortcut.is_file()
        # The installed desktop must reopen the run without the solver's library paths.
        if not shell:
            env = {
                key: env[key]
                for key in (
                    "SystemRoot",
                    "TEMP",
                    "TMP",
                    "HOME",
                    "LANG",
                    "QT_QPA_PLATFORM",
                    "XDG_CONFIG_HOME",
                )
                if key in env
            }
            env.update(
                PATH=str(desktop.parent),
                MORPHOPT_EXECUTABLE=str(root / "missing-engine"),
                MORPHOPT_PYTHON=str(root / "missing-python"),
            )
        for args in ((result,), ("--result", result), ("--result", shortcut.as_uri())):
            report = invoke(desktop, "--check", *args)
            location, iteration = report.splitlines()
            assert location.startswith("Result: ") and Path(
                location.removeprefix("Result: ")
            ).samefile(result), report
            assert iteration == "Iteration: 1", report

        checkpoint = result / "log/geometry/actuator/Surface-0_iter-0.cpgeo"
        request = root / "surface.json"
        request.write_text(
            json.dumps({"checkpoint": str(checkpoint), "seed_size": 2}),
            encoding="utf-8",
        )
        surface = root / "surface.vtp"
        invoke(desktop, "--worker", "sample", request, surface)
        assert re.search(rb'NumberOfPolys="[1-9][0-9]*"', surface.read_bytes())

        archive = result / "log/femodel&results"
        request = root / "field.json"
        request.write_text(
            json.dumps(
                {
                    "model": str(archive / "femodel_1.tfea"),
                    "result": str(archive / "result_load_case_1_iter_1.tres"),
                    "case": "load_case_1",
                }
            ),
            encoding="utf-8",
        )
        invoke(desktop, "--worker", "analyze", request, root / "saved")
        view = (root / "saved.vtp").read_bytes()
        assert all(key in view for key in (b"U_mag", b"S_Mises", b"E11"))


if __name__ == "__main__":
    main(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
