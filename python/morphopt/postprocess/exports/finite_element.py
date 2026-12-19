"""Export TorchFEA snapshots and Abaqus input decks."""

from __future__ import annotations

import json
import shutil
from collections.abc import Iterable
from dataclasses import dataclass
from pathlib import Path
from tempfile import TemporaryDirectory

from ...utils.paths import sanitize_name
from .._runtime import cpu_torch_defaults
from ..archive import OptimizationArchive


@dataclass(frozen=True)
class NativeResultSnapshot:
    """Describe one native TorchFEA result selected for export with its shared model."""

    key: str
    result_path: str | None
    case: str | None = None
    analysis_number: str | int | None = None
    created_at: str | None = None

    def filename(self, prefix: str) -> str:
        """Build the solution filename used by the native export manifest.

        Args:
            prefix (str): Validated filename prefix.

        Returns:
            str: Filename for the selected case or independent analysis.
        """
        label = (
            f"case{self.case}"
            if self.analysis_number is None
            else f"analysis{self.analysis_number}"
        )
        return normalize_export_name(f"{prefix}_{label}.tres")


def normalize_export_name(name: str) -> str:
    """Accept a portable filename prefix, never a path or Windows device name.

    Args:
        name (str): Name identifying the item in its owning collection.

    Returns:
        str: Accept a portable filename prefix, never a path or Windows device name.
    """
    name = name.strip()
    if not name or sanitize_name(name) != name:
        raise ValueError("Invalid export filename prefix.")
    return name


def export_native_results(
    directory: str | Path,
    *,
    name: str,
    iteration: int,
    model_path: str | Path,
    results: Iterable[NativeResultSnapshot],
    source: str,
) -> Path:
    """Copy one iteration and every saved case/analysis into a new directory.

    All results share the iteration model. Restore each result's work_condition before using it
    with that model. Files remain directly loadable by torchfea.load_model() and
    StaticResult.load().

    Args:
        directory (str | Path): Directory in which output files or child directories are
            created.
        name (str): Name identifying the item in its owning collection.
        iteration (int): Iteration index associated with the saved or current model state.
        model_path (str | Path): Path to the saved TorchFEA finite-element model.
        results (Iterable[NativeResultSnapshot]): Results retained in their registered load-case
            or export order.
        source (str): Source object, path, or metadata from which the operation reads its input.

    Returns:
        Path: Directory containing the model, result files and manifest.
    """
    name = normalize_export_name(name)
    model_name = f"{name}_femodel.tfea"
    files = {model_name: Path(model_path)}
    records = []
    for result in results:
        result_name = None
        if result.result_path is not None:
            result_name = result.filename(name)
            files[result_name] = Path(result.result_path)
        records.append(
            {
                "key": result.key,
                "model": model_name,
                "result": result_name,
                "case": result.case,
                "analysis_number": result.analysis_number,
                "created_at": result.created_at,
            }
        )
    # Check the complete snapshot list before creating any output files.
    for path in files.values():
        if not path.is_file():
            raise FileNotFoundError(path)
    parent = Path(directory)
    parent.mkdir(parents=True, exist_ok=True)
    suffix = 1
    while True:
        target = parent / (name + (f"_{suffix}" if suffix > 1 else ""))
        try:
            target.mkdir()
            break
        except FileExistsError:
            suffix += 1
    try:
        for file_name, path in files.items():
            shutil.copyfile(path, target / file_name)
        manifest = {
            "format": "torchfea",
            "version": 1,
            "source": source,
            "name": name,
            "iteration": iteration,
            "model": model_name,
            "results": records,
            "restore_work_conditions": True,
        }
        (target / f"{name}_manifest.json").write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8"
        )
    except Exception:
        shutil.rmtree(target)
        raise
    return target


def export_history_inp(
    folder: str,
    iteration: int,
    case: str | None,
    destination: str,
    nlgeom: bool = True,
) -> Path:
    """Export an undeformed iteration mesh or a complete static analysis to Abaqus.

    Args:
        folder (str): Optimization result directory.
        iteration (int): Saved iteration number.
        case (str | None): Load case to export, or None for the mesh alone.
        destination (str): Output INP path.
        nlgeom (bool): Enable nonlinear geometry in the exported step.

    Returns:
        Path: Path to the completed input deck.
    """
    from ..._bindings import torchfea

    archive = OptimizationArchive(folder)
    output = Path(destination)
    with cpu_torch_defaults(), TemporaryDirectory(dir=output.parent) as temporary:
        model_path = archive.fea_model_path(iteration)
        staged = Path(temporary) / "model.inp"
        controller = torchfea.load_model(model_path, devices="cpu")
        definition = controller.definition
        if case is None:
            # Mesh-only export excludes all assembly and step information.
            controller = torchfea.FEAController(
                torchfea.assembly.AssemblyDefinition(parts=definition.parts)
            )
        else:
            result = torchfea.solver.StaticResult.load(
                archive.fea_result_path(case, iteration)
            )
            controller.set_solver(torchfea.solver.StaticImplicitSolver())
            controller.solver.add_step(result.work_condition)
            for part in definition.parts.values():
                for block in part.elements.values():
                    for name, material in block.materials.items():
                        if isinstance(
                            material, torchfea.materials.NeoHookeanLnJDefinition
                        ):
                            params = material.parameters
                            block.materials[name] = (
                                torchfea.materials.NeoHookeanDefinition(
                                    torchfea.materials.NeoHookeanParameters(
                                        params.mu, params.kappa
                                    )
                                )
                            )
        torchfea.inp.FeaInp.from_controller(controller, nlgeom=nlgeom).to_inp(staged)
        if case is None:
            # The native deck writer always emits a default step, even for an empty solver.
            parts = []
            copying = False
            for line in staged.read_text(encoding="utf-8").splitlines(keepends=True):
                keyword = line.split(",", 1)[0].strip().lower()
                if keyword == "*part":
                    copying = True
                if copying:
                    parts.append(line)
                if keyword == "*end part":
                    copying = False
            if not parts:
                raise ValueError("TorchFEA did not export any parts.")
            staged.write_text(
                "*Heading\nMorphOpt part meshes\n" + "".join(parts), encoding="utf-8"
            )
        staged.replace(output)
    return output
