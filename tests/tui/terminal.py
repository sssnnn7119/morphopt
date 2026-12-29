"""Exercise the terminal UI with an actual .morph task, engine, and checkpoint."""

import csv
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time


def snapshot(*args):
    output = subprocess.check_output([binary, "--lang", "en", "--snapshot", *args])
    return re.sub(r"\033\[[0-9;]*m", "", output.decode())


def interactive(root):
    import fcntl
    import pty
    import select
    import struct
    import termios

    task = json.loads(example.read_text(encoding="utf-8"))
    nodes = {node["kind"]: node for node in task["root"]["children"]}
    part = nodes["geometry"]["children"][0]
    part["params"]["fea_seed_size"] = 2
    for child in part["children"]:
        if child["kind"] == "surface":
            child["params"]["seed_size"] = 2
    nodes["updater"]["params"]["geometry"][0]["max_step_iter"] = 3
    # Keep the output field visible even when the runner has a long TMPDIR.
    task["result_folder"] = "result folders"
    source = root / "0 bending task.morph"
    source.write_text(json.dumps(task), encoding="utf-8")

    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 36, 120, 0, 0))
    process = subprocess.Popen(
        [binary, source, "--lang", "en", "--device", "cpu"],
        cwd=root, stdin=slave, stdout=slave, stderr=slave, env=dict(os.environ, TERM="xterm-256color")
    )
    os.close(slave)

    pending = b""

    def wait_for(expected, budget=90, *, absent=None, end=b"\0"):
        nonlocal pending
        frame = b""
        deadline = time.monotonic() + budget
        while time.monotonic() < deadline:
            # FTXUI flushes each screen with NUL. A PTY read can split or combine frames.
            if end in pending:
                frame, _, pending = pending.partition(end)
                if expected in frame and (absent is None or absent not in frame):
                    return frame
            elif select.select([master], [], [], 0.25)[0]:
                pending += os.read(master, 65536)
        text = re.sub(r"\033\[[0-9;?]*[a-zA-Z]", "", frame.decode(errors="replace"))
        raise AssertionError((expected, re.sub(" +", " ", text[-5500:])))

    try:
        wait_for(b"READY")
        for key, expected in [
            (b"j", b"init_location"),
            (b"j", b"surface_0_Bottom"),
            (b"j", b"step_values"),
            (b"j", b"kappa"),
            (b"j", b"reference_point"),
            (b"j", b"task_step_list"),
            (b"j", b"initial_tolerance"),
            (b"\r", b"Rows"),
            (b"\x1b[F", b"CPGEOMirror"),
            (b"\x1b[D", b"Inspect"),
            (b"k", b"task_step_list"),
        ]:
            os.write(master, key)
            wait_for(expected, 5)
        for name, keys in [("beam", b"\x1b[F"), ("shape", b"\x1b[Fk")]:
            generated = root / f"{name}.morph"
            for key, expected in [
                (b"W", b"Quick start"),
                (keys + b"\r", b"Generate editable task"),
                (b"jjj\r1.65\r", b"1.65"),
                (b"s", b"Task generated"),
                (b"u", b"Generate editable task"),
                (b"y", b"Task name"),
                (b"s", b"Save as"),
                (os.fsencode(generated) + b"\r", b"Saved "),
                (b"q", os.fsencode(generated.name)),
            ]:
                os.write(master, key)
                wait_for(expected, 8)
            assert json.loads(generated.read_text(encoding="utf-8"))["quickstart"]["mesh_size"] == 1.65
            subprocess.run([binary.with_name("morphopt"), "check", generated], check=True)
        # A new task starts empty even when another task is open.
        blank = root / "blank.morph"
        os.write(master, b"N")
        wait_for(b"Task name", 5)
        os.write(master, b"M")
        wait_for(b"Save and open overview", 5)
        os.write(master, b"\x1b")
        # The editor title stays visible behind the modal until Escape is processed.
        wait_for(b"Task name", 5, absent=b"Save and open overview")
        for key, expected in [
            (b"m", b"Save and open overview"),
            (os.fsencode(blank) + b"\r", b"No committed steps"),
            (b"1", b"Task definition"),
            (b"2", b"Press C to check"),
            (b"1", b"Task definition"),
            (b"D", b"Task name"),
            (b"\rTemporary\r", b"Temporary"),
            (b"m", b"Save changes and open overview?"),
            (b"j\r", b"Task name"),
            (b"q", b"Discard unsaved"),
            (b"j\r", b"Inspect"),
        ]:
            os.write(master, key)
            wait_for(expected, 5)
        assert not (root / "morphopt_assets").exists()
        empty = json.loads(blank.read_text(encoding="utf-8"))
        assert empty["label"] == empty["root"]["name"] == "untitled"
        assert empty["result_folder"] == "outputs/untitled"
        assert "quickstart" not in empty
        sections = {child["kind"]: child for child in empty["root"]["children"]}
        assert list(sections) == ["geometry", "loads", "steps", "materials", "objective", "solver", "updater"]
        assert all(not section["children"] for section in sections.values())
        assert sections["steps"]["params"]["step_values"] == {"load_case_1": {}}
        assert sections["objective"]["params"]["objective_function"] == {"variables": {}, "expression": ""}
        assert not sections["objective"]["params"]["objective_terms"]
        assert sections["updater"]["params"] == {"geometry": [], "materials": []}

        # Save must include external scripts. A missing input leaves the source task intact.
        asset_task = root / "1 assets.morph"
        definition = example.with_name("03_bending_actuator_python.morph").read_bytes()
        asset_task.write_bytes(definition)
        for key, expected in [
            (b"o", b"Open task or result folder"),
            (b"jj\r", b"1 assets.morph"),
            (b"D", b"Task name"),
            (b"s", b"Missing asset:"),
        ]:
            os.write(master, key)
            wait_for(expected, 5)
        assert asset_task.read_bytes() == definition
        script = example.with_name("bending_objective.py")
        (root / script.name).write_bytes(script.read_bytes())
        assets = root / "morphopt_assets"
        assets.mkdir()
        (assets / script.name).write_bytes(b"# another task")
        relocated = root / "copy" / "saved.morph"
        for key, expected in [
            (b"\x1b[Fk\r", b"Saved "),  # Task > Save
            (b"s", b"Saved "),
            (b"\x1b[F\r", b"Save as"),  # Task > Save as
            (os.fsencode(relocated) + b"\r", b"Saved "),
            (b"s", b"Saved "),
            (b"q", b"saved.morph"),
            (b"o", b"Open task or result folder"),
            (b"\x1b[D", b"0 bending task.morph"),
            (b"j\r", b"Inspect"),
        ]:
            os.write(master, key)
            wait_for(expected, 5)
        assert (assets / script.name).read_bytes() == b"# another task"
        assert len(list(assets.iterdir())) == 2
        for saved in (asset_task, relocated):
            doc = json.loads(saved.read_text(encoding="utf-8"))
            objective = next(n for n in doc["root"]["children"] if n["kind"] == "objective")
            path = objective["params"]["objective_function"]["variables"]["objective"]["file"]
            assert path == "morphopt_assets/bending_objective_2.py"
            assert (saved.parent / path).read_bytes() == script.read_bytes()
        subprocess.run([binary.with_name("morphopt"), "check", relocated], check=True)

        edited = root / "edited.morph"
        created = root / "created.morph"
        for key, expected in [
            (b"N", b"Task name"),
            # At the root, Left focuses the module list and never exits the task.
            (b"\x1b[D", b"Select module"),
            (b"\x1b[Dj", b"Add part"),
            (b"\x1b[C+", b"BoundaryPart"),
            (b"\r", b"Add surface"),
            (b"\x1b[D", b"Add part"),
            (b"\x1b[D", b"Select module"),
            (b"\r\r", b"Add surface"),
            (b"+j\r", b"cpgeo_cylinder"),
            (b"j\r", b"Fix both end caps"),
            (b"3+" + b"j" * 12 + b"\r", b"RP_1"),
            (b"3+" + b"j" * 9 + b"\rjj\rj\r", b"surface_0_Bottom"),
            (b"3+" + b"j" * 11 + b"\rjjj\rjj\r", b"surface_0_Head"),
            (b"3+\rjj\r\r", b"surface_0_All"),
            (b"4\rj\r\r0.05\r", b"0.05"),
            (b"5+\r", b"NeoHookean"),
            (b"6+", b"Add objective"),
            (b"\r", b"Workspace"),
            (b"\r", b"term_0"),
            (b"\x1b[D+\rjj\r", b"Replace function from template"),
            (b"\x1b[D", b"term_0 + v1"),
            (b"\r", b"Replace function from template"),
            (b"\x1b[Fk\r", b"Reference-point displacement"),
            (b"j\r\r\r", b"F2 to confirm"),
            (b"\x1bOQ", b"Replace function from template"),
            (b"6+j\r", b"Metric 0"),
            (b"\x1b[D\x1b[D", b"Select module"),
            (b"8+\r\r", b"part1"),
            (b"a", b"Save as"),
            (os.fsencode(root / "created") + b"\r", b"Saved "),
            (b"1\x1b[Fkk\r", b"Press C to check"),  # Task > Open overview
            (b"o", b"Open task or result folder"),
            (b"j\r", b"Inspect"),
            (b"D", b"Task name"),
            (b"\x1b[D", b"Select module"),
            (b"6+\r\r", b"term_0"),
            (b"\x1b[D", b"-positive_ry + negative_ry + term_0"),
            (b"u1", b"Task name"),
            (b"\r", b"Type to replace"),
            (b"Changed\r", b"Changed"),
            (b"u", b"03_bending_actuator"),
            (b"y", b"Changed"),
            (b"a", b"Save as"),
            (os.fsencode(edited) + b"\r", b"Saved "),
            (b"m", b"Press C to check"),
        ]:
            os.write(master, key)
            frame = wait_for(expected, 5)
            if expected == b"Type to replace":
                # A centered modal must leave the shortcut bar at the bottom of the 36-row PTY.
                tail = frame.split(expected)[-1]
                assert b"Module" in tail and tail.split(b"Module")[0].count(b"\n") >= 12
        model = json.loads(created.read_text(encoding="utf-8"))
        sections = {child["kind"]: child for child in model["root"]["children"]}
        assert sections["steps"]["params"]["step_values"]["load_case_1"] == {"pressure_1": [0.05]}
        loads = {node["params"]["type"]: node["params"] for node in sections["loads"]["children"]}
        assert loads["BoundaryCondition"]["set_nodes_name"] == "surface_0_Bottom"
        assert loads["Couple"]["set_nodes_name"] == "surface_0_Head"
        objective = sections["objective"]["params"]["objective_function"]
        assert objective["expression"] == "term_0 + v1"
        assert len(sections["objective"]["params"]["metrics_terms"]) == 1
        assert "term_0 + v1" in snapshot(created)
        assert "reference_point_motion.norm()" in objective["variables"]["v1"]["source"]
        subprocess.run([binary.with_name("morphopt"), "check", created], check=True)
        assert json.loads(edited.read_text(encoding="utf-8")) == dict(task, label="Changed", root=dict(task["root"], name="Changed"))
        assert json.loads(source.read_text(encoding="utf-8")) == task
        os.write(master, b"D7")
        wait_for(b"Worker count")
        os.write(master, b"\r2\r")
        wait_for(b"worker 2", 5)
        os.write(master, b"m")
        wait_for(b"Press C to check")
        os.write(master, b"C")
        wait_for(b"CHECKED")
        os.write(master, b"r")
        frame = wait_for(b"result folders")
        assert b"Continuous" in frame and b"Solver worker 2" in frame
        os.write(master, b"\t\t3\t")
        wait_for(b"Solver worker 3")
        os.write(master, b"\x1b")
        wait_for(b"CHECKED", 5, absent=b"Run optimization")
        os.write(master, b"r")
        frame = wait_for(b"result folders")
        assert b"Solver worker 2" in frame and b"Solver worker 3" not in frame
        os.write(master, b"\r")
        # Interrupt startup with a single key, before there is a checkpoint to resume.
        wait_for(b"Stop now")
        os.write(master, b"S")
        wait_for(b"STOPPED", 5)
        os.write(master, b"r")
        wait_for(b"Run optimization", 5)
        os.write(master, b"\r")
        wait_for(b"Stop now")
        os.write(master, b"q")
        wait_for(b"Press S to stop", 5)
        # The next iteration must not be saved by the stop request.
        wait_for(b"1 / 1")
        os.write(master, b"s")
        wait_for(b"STOPPED", 5)
        # Editing returns to the source. Leaving it unchanged keeps the resumable checkpoint.
        os.write(master, b"d")
        wait_for(b"edited.morph", 5)
        os.write(master, b"q")
        wait_for(b"STOPPED", 5)
        (history,) = (root / "result folders").glob("*/log/history_record.csv")
        run = history.parent.parent
        assert "1 / 1" in snapshot("--attach", run)
        assert "max_step_iter=3" in snapshot("--attach", run, "--page", "task")
        os.write(master, b"r")
        wait_for(b"Additional steps")
        os.write(master, b"1\r")
        wait_for(b"COMPLETE")
        log = (run / "log/morphopt.log").read_text(encoding="utf-8")
        assert log.count('device: cpu, solver devices: ["cpu","cpu"]') == 2
        with (run / "log/history_record.csv").open() as f:
            assert [row["iteration"] for row in csv.DictReader(f)] == ["1", "2"]
        for key, expected in [
            (b"3", b"Stage times"),
            (b"4", b"Distance_0"),
            (b"5", b"morphopt.log"),
            (b"l", b"torchfea.log"),
            (b"1", b"Task definition"),
            (b"?", b"Shortcuts"),
        ]:
            os.write(master, key)
            wait_for(expected, 5)
        os.write(master, b"\r")
        wait_for(b"Task definition")
        tables = root / "tables"
        for key, expected in [
            (b"X", b"FE results"),
            (b"\r", b"load_case_1"),
            (b"\r", b"New output directory"),
            (os.fsencode(tables) + b"\r", b"Operation complete"),
        ]:
            os.write(master, key)
            wait_for(expected, 30)
        assert (tables / "fields.csv").is_file()
        os.write(master, b"q")
        # The final summary is plain stdout after FTXUI has restored the terminal.
        wait_for(b"Result:", 3, end=b"\n")
        assert process.wait(timeout=3) == 0
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()
        os.close(master)


binary, example = (Path(arg).absolute() for arg in sys.argv[1:])
new_task = snapshot("--new")
assert "Task name" in new_task and "outputs/untitled" in new_task
assert "03_bending_actuator" not in new_task and "Quick start" not in new_task
assert "Save as" in new_task and "Export task" not in new_task
assert "Task name" in snapshot("--edit", example)
assert "Open overview" in new_task and "M Overview" in new_task
assert "cuda:3" in snapshot("--edit", example, "--device", "cuda:3")
assert "2 workers" in snapshot(example, "--solver-devices", "cpu,cpu")
summary = snapshot(example)
assert "Continuous" in summary
assert "1 Task  2 Overview  3 History  4 Optimizers  5 Logs" in summary
assert "Tools" not in summary
assert "Press C to check" in snapshot(example, "--page", "overview")
for value in ("03_bending_actuator", "surface_0", "surface_1", "fix_end_caps=false",
              "pressure_1=[0.06]", "NeoHookeanLnJ", "-positive_ry + negative_ry",
              "AdaptiveShapeUpdate", "max_step_length=0.5", "Fairness", "min_distance"):
    assert value in summary, value
gripper = snapshot(example.with_name("05_gripper.morph"))
assert "X Tools" in gripper
assert "VolFrac" in gripper and "term_0" in gripper
assert "gauss_order=2" in snapshot(example.with_name("04_workspace3T.morph"))
with tempfile.TemporaryDirectory() as tmp:
    directory = Path(tmp)
    log = directory / "log"
    log.mkdir()
    (log / "history_record.csv").write_bytes(
        b'iteration,objective,metrics,time,num_elements,num_nodes,optimizers\r\n'
        b'1,5,"{""angle"":1.2}",{},32,19,{}\r\n'
        b'2,4,"{""angle"":1.8}",{},32,19,"{""beam"":{""constraint_weights"":{""Distance_0"":2.5}}}"\r\n'
    )
    (log / "morphopt.log").write_text("Engine checkpoint")
    text = snapshot("--attach", directory)
    assert "2 / 2" in text and "angle" in text and "1.8" in text and "READ ONLY" in text
    assert "Distance_0" in snapshot(directory, "--page", "optimizers")
    assert "Engine checkpoint" in snapshot(directory, "--page", "logs")
    assert "Stage times" in snapshot(directory, "--page", "history")
    (directory / "scripts").mkdir()
    (directory / "scripts/MAIN_SCRIPT_FOR_RESTART.morph").write_bytes(example.read_bytes())
    (log / "morphopt.log").write_text(
        'Start step: 1, device: cpu, solver devices: ["cpu"]\n'
        'Start step: 2, device: cuda:4, solver devices: ["cpu","cpu"]\n'
    )
    assert "Archive copy" in snapshot("--edit", directory)
    resume = snapshot(directory, "--page", "task")
    assert "cuda:4" in resume and "2 workers" in resume
    if os.name == "posix":
        interactive(directory)
