"""Open a real task and its completed CPU run through the native desktop CLI."""

import json
import os
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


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
            OMP_NUM_THREADS="3",
            MKL_NUM_THREADS="3",
        )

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
        for args in ((result,), ("--result", result), ("--result", shortcut.as_uri())):
            report = invoke(desktop, "--check", *args)
            location, iteration = report.splitlines()
            assert location.startswith("Result: ") and Path(
                location.removeprefix("Result: ")
            ).samefile(result), report
            assert iteration == "Iteration: 1", report


if __name__ == "__main__":
    main(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
