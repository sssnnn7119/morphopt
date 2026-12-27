"""Exercise native field export, saved controls, sparse load cases and independent solves."""

import json
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "morphopt"))
from pressure_case import solve


def run(executable: Path) -> None:
    """Create a temporary archive and verify exported field values and file identities.

    Args:
        executable: Native archive integration test built with the same widgets as the UI.

    Returns:
        None. An invalid view, export or changed source fails the test.
    """
    with TemporaryDirectory(prefix="MorphOpt archive ") as temporary:
        root = Path(temporary)
        folder = root / "log/femodel&results"
        folder.mkdir(parents=True)
        controller, (result,) = solve(1.0, {"0": 0.04})
        for step in (1, 2):
            controller.save_model(folder / f"femodel_{step}.tfea")
            for case in (0, 7):
                result.save(folder / f"result_{case}_iter_{step}.tres")
        controller.save_model(folder / "femodel_3.tfea")
        (folder / "load_cases.json").write_text('["0","7"]', encoding="utf-8")
        original = {p: p.read_bytes() for p in folder.iterdir()}
        (root / "log/history_record.csv").write_text(
            "iteration,objective\n1,2.0\n2,1.0\n", encoding="utf-8"
        )
        body = {
            "name": "body",
            "params": {"simp_ratio_min": 0.01, "materialpenalty": 3},
        }
        task = {"root": {"children": [{"kind": "materials", "children": [body]}]}}
        (root / "MAIN_SCRIPT_FOR_RESTART.morph").write_text(
            json.dumps(task), encoding="utf-8"
        )
        material = root / "log/materials/body"
        material.mkdir(parents=True)
        controls = np.full((40, 4, 4), 0.4)
        controls[:20] = 2.0
        np.savez(
            material / "simp_material_iter_2.npz",
            cps=controls,
            bsp_size=controls.shape,
            bounding_box=[0.0, 80.0, 0.0, 8.0, 0.0, 8.0],
            degree=[2],
        )
        subprocess.run([executable, root], check=True, timeout=120)
        assert original == {p: p.read_bytes() for p in folder.iterdir()}
        lines = (root / "body/voxels.obj").read_text(encoding="utf-8").splitlines()
        x = np.unique(
            [float(line.split()[1]) for line in lines if line.startswith("v ")]
        )
        assert 38 <= x[-1] <= 42
        np.testing.assert_allclose(np.diff(x), 2)
        with np.load(root / "displacements.npz", allow_pickle=False) as data:
            meta = json.loads(str(data["__metadata__"]))
            assert meta["source"]["iteration"] == 2
            assert meta["source"]["analysis_number"] == 1
            assert data["U"].shape == (4,)
        manifest = json.loads(
            (root / "iteration/iteration_manifest.json").read_text(encoding="utf-8")
        )
        assert [item["case"] for item in manifest["results"]] == ["0", "7", "7"]


if __name__ == "__main__":
    run(Path(sys.argv[1]))
