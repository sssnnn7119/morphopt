"""Exercise task and result launch targets independently of the window manager."""

import sys
from unittest.mock import Mock

import pytest
from morphopt.ui import app, mainwindow


def test_help_does_not_require_a_display(monkeypatch, capsys):
    monkeypatch.setattr(sys, "argv", ["morphopt-ui", "--help"])
    monkeypatch.setattr(
        app, "create_application", lambda: pytest.fail("Qt was initialized")
    )
    assert app.main() == 0
    assert "--result" in capsys.readouterr().out


@pytest.mark.parametrize("mode", ["task", "result", "desktop", "empty"])
def test_launch_target(monkeypatch, tmp_path, mode):
    task = tmp_path / "bending model.morph"
    desktop = tmp_path / "Open MorphOpt.desktop"
    desktop.touch()
    flags = {
        "task": [str(task)],
        "result": ["--result", str(tmp_path)],
        "desktop": ["--result", desktop.as_uri()],
        "empty": [],
    }
    argv = ["morphopt-ui", *flags[mode]]
    application = Mock()
    application.arguments.return_value = argv
    application.exec.return_value = 0
    window = Mock()
    monkeypatch.setattr(sys, "argv", argv)
    monkeypatch.setattr(app, "create_application", lambda: application)
    monkeypatch.setattr(mainwindow, "MainWindow", lambda: window)
    assert app.main() == 0
    window.show.assert_called_once()
    if mode == "task":
        window.load_definition.assert_called_once_with(task)
    else:
        window.load_definition.assert_not_called()
    if mode in {"result", "desktop"}:
        window.open_result_folder.assert_called_once_with(tmp_path)
    else:
        window.open_result_folder.assert_not_called()
