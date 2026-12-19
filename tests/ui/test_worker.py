"""The unified worker restores and converts a complete CAD definition."""

import json
import subprocess
import sys
from pathlib import Path
from unittest.mock import Mock

from morphopt.ui import launcher, processes
from morphopt.ui.application import ProblemLibrary
from morphopt.ui.model.node_types.cad import BoxOperationNode
from morphopt.ui.model.node_types.parts import BoundaryPartNode, CADPartNode


def test_native_and_python_workers_keep_separate_library_paths(tmp_path, monkeypatch):
    binary = tmp_path / "安装 路径/morphopt.exe"
    environment = Mock(
        return_value={"PATH": str(binary.parent), "PYTHONIOENCODING": "ascii"}
    )
    launch = Mock()
    monkeypatch.setattr(processes, "_environment", environment)
    monkeypatch.setattr(subprocess, "Popen", launch)
    monkeypatch.setenv("PATH", "python-environment")
    launcher._start_headless_process([str(binary), "run", "任务.morph"], str(tmp_path))
    native = launch.call_args.kwargs["env"]
    assert native["PATH"] == str(binary.parent)
    assert native["PYTHONIOENCODING"] == "utf-8"
    launcher._start_headless_process([sys.executable, "task.py"], str(tmp_path))
    assert launch.call_args.kwargs["env"]["PATH"] == "python-environment"
    environment.assert_called_once_with(binary)


def test_cad_conversion_worker_returns_fixed_stl_and_structured_response(tmp_path):
    problem = ProblemLibrary.create_blank()
    part = CADPartNode(name="body")
    part.add_cad_operation(BoxOperationNode(name="box", dx=2, dy=3, dz=4))
    problem.add_part(part)
    before = problem.to_dict()
    request = tmp_path / "定义.json"
    request.write_text(
        json.dumps({"action": "convert_cad", "problem": before, "part": part.name}),
        encoding="utf-8",
    )
    process = subprocess.run(
        [
            sys.executable,
            "-c",
            (
                "import sys; from morphopt.ui.worker import execute; execute(sys.argv[1]); "
                "assert 'PySide6.QtWidgets' not in sys.modules"
            ),
            str(request),
        ],
        check=False,
        capture_output=True,
        timeout=45,
    )
    assert process.returncode == 0, process.stderr.decode("utf-8", errors="replace")
    response = json.loads((tmp_path / "response.json").read_text(encoding="utf-8"))
    replacement = BoundaryPartNode.from_dict(
        json.loads(Path(response["path"]).read_text())
    )
    assert replacement.name == part.name
    assert len(replacement.surfaces) == 1
    surface = replacement.surfaces[0]
    path = Path(surface.path_stl)
    assert path == tmp_path / "assets" / "surface_0.stl"
    assert path.stat().st_size > 0
    assert problem.to_dict() == before
