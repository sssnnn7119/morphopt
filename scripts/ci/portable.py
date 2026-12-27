"""Exercise a relocated desktop from the wheel or standalone installation."""

import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import cpgeo
import numpy as np


def check_portable(source: Path) -> None:
    """Check animation codecs, open tasks and run geometry workers with only the shipped bin tree.

    Args:
        source: Installed directory containing the desktop and its private libraries.
    """
    suffix = ".exe" if os.name == "nt" else ""
    engine = "morphopt" + suffix
    with TemporaryDirectory(prefix="MorphOpt relocated ") as temporary:
        root = Path(temporary).resolve()
        folder = shutil.copytree(
            source, root / "desktop bin", ignore=shutil.ignore_patterns(engine)
        )
        desktop = folder / ("morphopt-ui" + suffix)
        assert desktop.is_file() and not (folder / engine).exists()
        # Wheel repair can insert hashes into the names of private libraries.
        libraries = [
            path.name.lower()
            for path in folder.rglob("*")
            if path.is_file() and {".dll", ".so", ".dylib"}.intersection(path.suffixes)
        ]
        # The static desktop must not ship shared VTK or MPI runtimes.
        forbidden = ("libvtk", "vtk", "libmpi", "msmpi", "mpich", "impi.")
        for library in libraries:
            assert not library.startswith(forbidden), library
        for name in ("gmsh", "cpgeo"):
            assert any(lib.startswith((name, "lib" + name)) for lib in libraries), name

        env = {
            key: os.environ[key]
            for key in ("SystemRoot", "TEMP", "TMP", "LANG")
            if key in os.environ
        }
        env.update(
            PATH=str(folder),
            HOME=str(root),
            QT_QPA_PLATFORM="offscreen",
            XDG_CONFIG_HOME=str(root),
            OMP_NUM_THREADS="1",
            MORPHOPT_EXECUTABLE=str(root / "missing-engine"),
            MORPHOPT_PYTHON=str(root / "missing-python"),
            TORCHFEA_GMSH_LIBRARY=str(root / "missing-gmsh"),
        )
        encoder = folder / ("ffmpeg" + suffix)
        for option, required in (
            ("-encoders", ("libx264", "gif")),
            ("-filters", ("palettegen", "paletteuse")),
        ):
            capabilities = subprocess.check_output(
                [encoder, "-hide_banner", option], cwd=root, env=env, text=True, timeout=15
            ).split()
            for name in required:
                assert name in capabilities, f"Missing FFmpeg capability {name}"

        if sys.platform == "linux":
            # A wheel RUNPATH can silently pick up a system copy of a bundled library.
            trace = subprocess.check_output(
                [desktop],
                cwd=root,
                env=dict(env, LD_TRACE_LOADED_OBJECTS="1"),
                text=True,
            )
            assert "not found" not in trace, trace
            for name, path in re.findall(r"(\S+) => (.+?) \(0x", trace):
                assert not name.lower().startswith(forbidden), trace
                local = folder / "lib" / name
                if local.is_file():
                    assert local.samefile(path), trace

        def run(*args: str | Path) -> str:
            result = subprocess.run(
                [desktop, *args], cwd=root, env=env, encoding="utf-8", errors="replace",
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=45,
            )
            assert result.returncode == 0, (args, result.returncode, result.stdout)
            # Gmsh can report an MPI conflict during initialization and still exit successfully.
            assert "PETSc Error" not in result.stdout, result.stdout
            return result.stdout

        examples = Path(__file__).resolve().parents[2] / "example"
        tasks = sorted(examples.glob("*.morph"))
        assert tasks, examples
        snapshot = subprocess.check_output(
            [folder / ("morphopt-tui" + suffix), "--snapshot", tasks[0]],
            cwd=root, env=env, timeout=15, encoding="utf-8",
        )
        assert tasks[0].stem in snapshot, snapshot
        for task in tasks:
            report = run("--check", task)
            assert f"Task: {task.stem}" in report, report

        request = root / "part.json"
        request.write_text(
            '{"part":{"kind":"part","name":"box","params":{"type":"CADPart","mesh_size":0.5},'
            '"children":[{"kind":"cad_operation","name":"block","children":[],'
            '"params":{"operation_type":"Box","operation_id":"block","x":0,"y":0,"z":0,"dx":2,"dy":2,"dz":2}}]}}',
            encoding="utf-8",
        )
        preview = root / "preview.json"
        run("--worker", "preview", request, preview)
        mesh = json.loads(preview.read_bytes())
        assert mesh["vertices"] and mesh["triangles"] and len(set(mesh["tags"])) == 6

        box = root / "box.step"
        run("--worker", "cad-step", request, box)
        assert b"MANIFOLD_SOLID_BREP" in box.read_bytes()

        # Only the test process uses Python to create this octahedral checkpoint.
        points = np.vstack((np.eye(3), -np.eye(3)))
        with cpgeo.CPGEO(points, cpgeo.triangulate_reference(points), 3) as sphere:
            sphere.save(root / "sphere.cpgeo")
        request = root / "sample.json"
        request.write_text(
            '{"checkpoint":"sphere.cpgeo","seed_size":0.4}', encoding="utf-8"
        )
        output = root / "surface.vtp"
        run("--worker", "sample", request, output)
        assert re.search(rb'NumberOfPolys="[1-9][0-9]*"', output.read_bytes())

        step = root / "sphere.step"
        run("--worker", "step", root / "sphere.cpgeo", step)
        solid = step.read_bytes()
        assert solid.count(b"MANIFOLD_SOLID_BREP") == 1 and b"CLOSED_SHELL" in solid
        assert solid.rstrip().endswith(b"END-ISO-10303-21;")


if __name__ == "__main__":
    check_portable(Path(sys.argv[1]))
