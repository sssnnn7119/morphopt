import json
import math
from copy import deepcopy
from pathlib import Path

import pyvista as pv
import torch
import torchfea

import morphopt

from ..constants import CONSTANT
from . import Params
from .protocal import ProtocalHistory, ProtocalInitializable, ProtocalSavable


class ObjectiveFunction(ProtocalInitializable, ProtocalSavable, ProtocalHistory):
    """Define the physical objective, named metrics, and adjoint sensitivity callbacks.

    Override objective_function() to return a differentiable scalar tensor and get_metrics() to
    return named scalar observations. fe_results is keyed by registered string load-case names.
    Call set_step() before reading work-condition-dependent assembly data for a case.
    """

    def __init__(self):
        """Initialize ObjectiveFunction and its configuration state.

        Returns:
            None.
        """
        self.value: torch.Tensor | None = None
        """Detached objective at the evaluated design, before its update."""
        self.fe: torchfea.FEAController = None
        """
        The FEA solver instance.
        """

        self._fe_results: dict[str, torchfea.solver.StaticResult] = {}
        self._states: dict[str, torchfea.StaticSensitivityState] | None = None
        self._jacobians: dict[str, dict[str, torch.Tensor]] | None = None

        self.jacobian_needed: list[str] = []
        """
        A list of load parameter names for which the jacobian is needed for sensitivity analysis.
        """

    @property
    def fe_results(
        self,
    ) -> (
        dict[str, torchfea.solver.StaticResult] | dict[str, torchfea.StaticSensitivityState]
    ):
        """Select equilibrium data for the current objective evaluation.

        Returns:
            dict: Solved results by load case, or borrowed differentiable states during the
                adjoint callback. Both expose generalized coordinates through gc.
        """
        return self._states if self._states is not None else self._fe_results

    @fe_results.setter
    def fe_results(self, results: dict[str, torchfea.solver.StaticResult]) -> None:
        """Replace the solved load cases and invalidate their cached derivatives.

        Args:
            results (dict[str, torchfea.solver.StaticResult]): Latest equilibrium results by step
                name.

        Returns:
            None: Subsequent evaluations use the new results.
        """
        self._fe_results = results
        self._jacobians = None

    def get_metrics(
        self,
    ) -> dict[str, float | torch.Tensor] | list[float | torch.Tensor]:
        """Return named scalars, or a list assigned names '0', '1', ... on recording.

        Returns:
            dict[str, float | torch.Tensor] | list[float | torch.Tensor]: Named scalar metrics, or a
                sequence assigned string names "0", "1", ... when recorded. Metrics are observations
                and do not alter the optimization objective.
        """
        return {}

    def evaluate(self) -> torch.Tensor:
        """Evaluate once and retain the value used by the outer iteration.

        Returns:
            torch.Tensor: Live scalar objective retaining its autograd graph. A detached copy is
                stored in value for history reporting.
        """
        value = self.objective_function()
        self.value = value.detach().clone()
        return value

    def history_data(self) -> dict[str, object]:
        """Supply the evaluated objective and named scalar metrics.

        Returns:
            dict[str, object]: Component-owned scalar or nested observations for the current
                iteration.
        """
        metrics = self.get_metrics()
        if isinstance(metrics, (list, tuple)):
            metrics = {str(index): value for index, value in enumerate(metrics)}
        return {
            "objective": self.value.item() if self.value is not None else None,
            "metrics": {
                name: value.item() if isinstance(value, torch.Tensor) else value
                for name, value in metrics.items()
            },
        }

    def objective_function(self):
        """Evaluate the differentiable physical objective for the current named FE results.

        Override this hook in the task script. The outer controller calls evaluate() once for the
        recorded objective; the adjoint solver may reevaluate this hook with differentiated FE
        states.

        Returns:
            torch.Tensor: Scalar physical objective minimized by the outer optimization.

        Raises:
            NotImplementedError: The task has not supplied an objective implementation.
        """
        raise NotImplementedError(
            "The objective_function method should be implemented in subclass."
        )

    def assembly(self, step: str) -> torchfea.assembly.Assembly:
        """Select the solved load case on a working assembly.

        Args:
            step (str): Registered load-case name.

        Returns:
            torchfea.assembly.Assembly: Read-only model for this evaluation. During an
                adjoint callback the view expires when the callback returns.
        """
        if self._states is not None:
            return self._states[step].apply()
        assembly = self.fe.assembly
        assembly.prepare()
        assembly.apply(None, self.fe_results[step].work_condition)
        return assembly

    def set_step(self, step: str) -> None:
        """Activate a solved load case for manual assembly.

        Args:
            step (str): Name of the solved load case.

        Returns:
            None: The selected assembly receives the saved load parameters.
        """
        self.assembly(step)

    def motion(self, step: str, name: str) -> torch.Tensor:
        """Extract global displacement or reference-point motion.

        Args:
            step (str): Name of the solved load case.
            name (str): Instance or reference-point name.

        Returns:
            torch.Tensor: Nodal translations of shape (N, 3) or six reference-point
                components.
        """
        assembly = self.assembly(step)
        start, end = assembly.get_rgc_slice(name)
        gc = self.fe_results[step].gc.to(assembly.device)
        values = assembly.gc_to_rgc(gc)[start:end].to(torch.get_default_device())
        return values.reshape(-1, 3) if name in self.fe.definition.instances else values

    def jacobian(self, step: str, name: str, load: str) -> torch.Tensor:
        """Extract motion derivatives and restore zero rows for fixed degrees of freedom.

        Args:
            step (str): Name of the solved load case.
            name (str): Instance or reference-point name.
            load (str): Load selected in jacobian_needed.

        Returns:
            torch.Tensor: Response rows in full coordinate order, one column per load
                parameter.
        """
        assembly = self.assembly(step)
        start, end = assembly.get_rgc_slice(name)
        if self._states is not None:
            matrix = self._states[step].jacobian[load]
        else:
            if self._jacobians is None:
                self._jacobians = torchfea.StaticSensitivityAnalyzer(
                    self.fe.definition, list(self._fe_results.values())
                ).get_jacobian(list(self.fe_results), self.jacobian_needed)
            matrix = self._jacobians[step][load]
        rows = assembly.get_free_rgc_indices().to(matrix.device)
        keep = (rows >= start) & (rows < end)
        response = matrix.new_zeros(end - start, matrix.shape[1]).index_copy(
            0, rows[keep] - start, matrix[keep]
        )
        return response.to(torch.get_default_device())

    def _adjoint_objective(
        self, states: dict[str, torchfea.StaticSensitivityState]
    ) -> torch.Tensor:
        # Native state views expire as soon as this callback returns.
        """Evaluate the objective while TorchFEA owns the differentiable state views.

        Args:
            states (dict[str, torchfea.StaticSensitivityState]): Borrowed states by load
                case.

        Returns:
            torch.Tensor: Scalar objective connected to the adjoint graph.
        """
        self._states = states
        try:
            value = self.objective_function()
            if self.jacobian_needed:
                self._jacobians = {
                    step: {
                        name: matrix.detach().to(device="cpu", copy=True)
                        for name, matrix in state.jacobian.items()
                    }
                    for step, state in states.items()
                }
            return value
        finally:
            self._states = None

    def sensitivity_analysis(self, params: Params) -> dict[str, torch.Tensor]:
        """Perform sensitivity analysis to compute the design sensitivity variables.

        Args:
            params (Params): The optimization parameters.

        Returns:
            dict[str, torch.Tensor]: Unscaled physical objective derivatives, keyed by parameter
                collection and flattened in each collection's variable order.
        """

        variables = params.obtain_design_sensitivity_vars(assembly=self.fe.assembly)
        sizes = [value.numel() for value in variables.values()]
        self._jacobians = None
        if not any(sizes):
            return variables

        # TorchFEA constructs a CPU design leaf and returns its gradient on CPU.
        # Keep the copies into each design collection differentiable.
        def unpack(vector: torch.Tensor) -> dict[str, torch.Tensor]:
            """Restore a flat native vector to the optimization devices.

            Args:
                vector (torch.Tensor): Design values or gradients in registration order.

            Returns:
                dict[str, torch.Tensor]: One flat tensor per design collection.
            """
            return {
                key: chunk.to(variables[key])
                for key, chunk in zip(variables, vector.split(sizes), strict=True)
            }

        def apply_func(assembly: torchfea.assembly.AssemblyDefinition, design: torch.Tensor) -> None:
            """Apply a differentiable design to the adjoint assembly.

            Args:
                assembly (torchfea.assembly.AssemblyDefinition): Temporary definition rebuilt by the analyzer.
                design (torch.Tensor): Native design leaf with gradients enabled.

            Returns:
                None: Writes the updated geometry, loads and materials into the assembly.
            """
            params.modify_assembly(unpack(design), assembly)

        analyzer = torchfea.StaticSensitivityAnalyzer(
            self.fe.definition, list(self._fe_results.values())
        )
        kwargs = dict(
            steps=list(self.fe_results),
            design=torch.cat([value.cpu() for value in variables.values()]),
            apply_design=apply_func,
            objective=self._adjoint_objective,
        )
        if self.jacobian_needed:
            design_gradients = analyzer.get_jacobian_sensitivity(
                loads=self.jacobian_needed, **kwargs
            )
        else:
            design_gradients = analyzer.get_sensitivity(**kwargs)

        morphopt.controller._detach_recursive(params)
        return unpack(design_gradients)

    @property
    def num_tasks(self) -> int:
        """Get the number of tasks.

        Returns:
            int: The number of tasks.
        """
        return len(self.fe_results)

    def pathlog_required(self):
        """Return log subdirectories required by this component.

        Returns:
            list[str]: Relative directory containing the model and its named load-case results.
        """
        return ["femodel&results"]

    def __getitem__(self, key):
        """Get the attribute with the given key.

        Args:
            key: The key of the attribute to get.

        Returns:
            The attribute value.

        Raises:
            KeyError: If the key is not found.
        """
        try:
            return getattr(self, key)
        except AttributeError:
            raise KeyError(f"'{key}' not found in FE_result") from None

    def get_mesh_case(self, case: str):
        """Return the meshes carrying the result of one load case.

        Args:
            case (str): Registered load-case name selecting the saved or current finite-element
                result.

        Returns:
            list[pv.DataSet]: One deformed visualization mesh per assembly instance, in assembly
                registration order.
        """
        # Create pyvista mesh
        from .mesh import assembly_meshes

        return list(assembly_meshes(self.fe, self.fe_results[case]).values())

    def plot(self, case: str) -> None:
        """Plot the FEA results for a specific case.

        Args:
            case (str): Registered string load-case name selecting the deformed meshes to display.

        Returns:
            None.
        """

        color_list = deepcopy(CONSTANT.KERNEL.VISUALIZATION.INSTANCE_COLORS)

        plotter = pv.Plotter(window_size=list(CONSTANT.KERNEL.VISUALIZATION.WINDOW_SIZE))

        # Create faces list for pyvista
        # Create pyvista mesh
        meshes = self.get_mesh_case(case)

        for meshidx, mesh in enumerate(meshes):
            plotter.add_mesh(mesh, color=color_list[meshidx % len(color_list)], opacity=1.0)

        # Approximate view
        plotter.set_background("white")
        plotter.enable_parallel_projection()
        azimuth = CONSTANT.KERNEL.VISUALIZATION.CAMERA_AZIMUTH_DEGREES
        elevation = CONSTANT.KERNEL.VISUALIZATION.CAMERA_ELEVATION_DEGREES
        plotter.view_vector(
            (
                math.cos(math.radians(azimuth)) * math.cos(math.radians(elevation)),
                math.sin(math.radians(azimuth)) * math.cos(math.radians(elevation)),
                math.sin(math.radians(elevation)),
            )
        )

        plotter.show()

    def save(self, foldpath: str, iteration: int) -> None:
        """Archive the solved model and each load case at the same iteration.

        Args:
            foldpath (str): Root log directory of the optimization run.
            iteration (int): Completed iteration shown in the history.

        Returns:
            None.
        """
        directory = Path(foldpath) / self.pathlog_required()[0]
        self.fe.save_model(str(directory / f"femodel_{iteration}.tfea"))
        for case in self.fe_results:
            self.fe_results[case].save(str(directory / f"result_{case}_iter_{iteration}.tres"))

        mapping = directory / "load_cases.json"
        temporary = mapping.with_suffix(".json.tmp")
        temporary.write_text(
            json.dumps(list(self.fe_results), ensure_ascii=False), encoding="utf-8"
        )
        temporary.replace(mapping)
