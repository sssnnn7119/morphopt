"""Round-trip both checkpoint formats through the optimizer or desktop STEP exporter."""

import os
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import cpgeo
import gmsh
import numpy as np


def cylinder(path: Path) -> None:
    """Save a periodic cylinder with clamped end rings."""
    rows, columns, degree = 10, 16, 3
    angle = np.linspace(0, 2 * np.pi, columns, endpoint=False)
    points = np.array(
        [
            [(4 * np.cos(t), 4 * np.sin(t), z) for t in angle]
            for z in np.linspace(0, 10, rows)
        ]
    )
    np.savez(
        path,
        size=np.array([rows, columns], dtype=np.int64),
        degree=np.array([degree], dtype=np.int64),
        knots_0=np.clip(np.arange(-degree, rows + 1) / (rows - degree), 0, 1),
        knots_1=np.arange(-degree, columns + degree + 1) / columns,
        control_points=points.reshape(-1, 3),
    )


def sphere(path: Path) -> None:
    """Save a small closed CPGEO surface with its reference map."""
    i = np.arange(80) + 0.5
    angle = i * np.pi * (3 - np.sqrt(5))
    z = 1 - 2 * i / i.size
    r = np.sqrt(1 - z**2)
    points = np.column_stack((r * np.cos(angle), r * np.sin(angle), z))
    cpgeo.CPGEO(3 * points, cpgeo.triangulate_reference(points)).save(path)


if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        root = Path(directory)
        env = dict(os.environ, TORCHFEA_GMSH_LIBRARY=str(gmsh.libpath))
        output = root / "solid.step"
        gmsh.initialize(readConfigFiles=False)
        try:
            gmsh.option.setNumber("General.Terminal", 0)
            for prepare, source in (
                (cylinder, root / "cylinder.npz"),
                (sphere, root / "sphere.cpgeo"),
            ):
                command = [*sys.argv[1:], "step", source, output]
                prepare(source)
                subprocess.run(command, env=env, check=True)
                gmsh.clear()
                model = gmsh.model
                (solid,) = model.occ.importShapes(str(output))
                model.occ.synchronize()
                assert solid[0] == 3
                faces = model.getBoundary([solid], oriented=False)
                assert not model.getBoundary(faces, oriented=False), "Open STEP shell"
                assert any(model.getType(*face) == "BSpline surface" for face in faces)
                volume = model.occ.getMass(*solid)
                if prepare is cylinder:
                    assert len(faces) == 3 and 460 < volume < 500
                else:
                    assert len(faces) > 3 and 50 < volume < 150

                # A failed export must leave the last complete STEP file untouched.
                previous = output.read_bytes()
                source.write_bytes(b"truncated")
                assert subprocess.run(command, env=env, check=False).returncode != 0
                assert output.read_bytes() == previous
        finally:
            gmsh.finalize()
