"""Read the native material snapshot independently as a grid and as a scene."""

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np
import pyvista as pv

if __name__ == "__main__":
    with TemporaryDirectory() as directory:
        log = Path(directory) / "log"
        subprocess.run([sys.argv[1], log], check=True)
        assert not (log / "params").exists()
        folder = log / "views/iteration_000001"
        assert (
            json.loads((folder / "load_cases.json").read_text(encoding="utf-8")) == {}
        )
        (path,) = folder.glob("*.vti")
        grid = pv.read(path)
        scene = pv.read(folder.with_suffix(".vtm"))
        block = scene["Material"]["solid"]["SIMP_BSPFieldMaterials"]["mesh_0"]
        assert grid.dimensions == (17, 9, 5)
        np.testing.assert_allclose(grid.bounds, (0, 4, 0, 2, 0, 1))
        np.testing.assert_allclose(grid.field_data["density_max"], 2.0)
        # The degree-one controls increase by 0.15, 0.03 and 0.01 per half unit.
        field = grid.points @ np.array([0.30, 0.06, 0.02])
        ratio = 1 / (1 + np.exp(-field))
        expected = 2 * (1e-5 + (1 - 1e-5) * ratio / (1 + 8 * (1 - ratio)))
        np.testing.assert_allclose(grid.point_data["density"], expected)
        np.testing.assert_allclose(block.point_data["density"], expected)
