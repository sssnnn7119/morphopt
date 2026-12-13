from pathlib import Path

import numpy as np
import torch
import torchfea

import morphopt

from ..constants import CONSTANT
from .modelparams import Params
from .protocal import ProtocalHistory, ProtocalInitializable, ProtocalSavable


class Solver(ProtocalInitializable, ProtocalSavable, ProtocalHistory):
    """Submit independent chains of load cases to the native TorchFEA scheduler."""

    def __init__(
        self,
        params: Params,
        num_process: int = CONSTANT.KERNEL.SOLVER.NUM_PROCESS,
        process_devices: list[str] | None = None,
        task_step_list: list[list[str]] | None = None,
    ) -> None:
        """Configure worker devices and ordered groups of named load cases.

        Args:
            params (Params): Model parameters containing geometry, finite-element declarations, and
                materials.
            num_process (int): The number of native workers to use for parallel computation. Defaults to
                one worker.
            process_devices (list[str] | None): One device name for each worker. Defaults to CPU
                for every worker.
            task_step_list (list[list[str]] | None): Ordered groups of named load cases; cases
                within a group use sequential warm starts.

        Returns:
            None.
        """

        super().__init__()

        self.params: Params = params

        if num_process < 1:
            raise ValueError("At least one TorchFEA worker is required.")
        self.num_process = num_process
        """
        int: The number of native workers to use for parallel computation.
        """

        self.process_devices = list(process_devices or [])
        if len(self.process_devices) > num_process:
            raise ValueError("process_devices cannot contain more entries than num_process")
        self.process_devices.extend(["cpu"] * (num_process - len(self.process_devices)))

        self.task_step_list = task_step_list
        """
        list[list[str]]: Ordered task groups; load cases run sequentially per group.
        """

    def initialize(self) -> None:
        """Initialize the Solver state.

        Returns:
            None.
        """
        names = list(self.params.feamodel.fea_steps_params)
        if not names:
            raise ValueError("At least one named load case is required.")
        groups = self.task_step_list or []
        registered = [name for group in groups for name in group]
        if len(set(registered)) != len(registered) or not set(registered) <= set(names):
            raise ValueError(
                "Solver task groups must reference existing load cases without duplicates."
            )
        # Each nested list is one native step chain; unassigned cases default to
        # separate singleton tasks in load-case registration order.
        self.task_step_list = [*groups, *[[name] for name in names if name not in registered]]

    def reinitialize(self, iteration: int) -> None:
        """Reinitialize the solver for a new iteration.

        Args:
            iteration (int): The current iteration number.

        Returns:
            None.
        """

    def solve(
        self, U_guess: dict[str, np.ndarray | None] | None = None
    ) -> dict[str, torchfea.solver.StaticResult]:
        """Solve chains of load cases using the native TorchFEA workers.

        Args:
            U_guess (dict[str, np.ndarray | None] | None): Initial coordinates by root name.
                None loads the previous iteration when geometry is fixed. Child steps inherit
                their parent solution.

        Returns:
            dict[str, torchfea.solver.StaticResult]: Converged results in load-case registration
                order.
        """
        fe = morphopt.controller.objfun.fe
        options = fe.solver.options
        options.worker_devices = self.process_devices
        fe.set_solver(torchfea.solver.StaticImplicitSolver(options))
        for group in self.task_step_list:
            parent = None
            for name in group:
                fe.solver.add_step(self.params.feamodel.work_condition(name), parent=parent)
                parent = name

        if U_guess is None:
            U_guess = self._previous_solution()
        roots = {group[0] for group in self.task_step_list if group}
        guesses = {
            name: torch.as_tensor(value, dtype=torch.float64, device="cpu")
            for name, value in (U_guess or {}).items()
            if name in roots and value is not None
        }
        # Keep the initialized assembly, including any finite-difference perturbations.
        solved = fe.solver.solve(fe.assembly, gc0=guesses or None)
        results = {result.name: result for result in solved}
        for result in results.values():
            if not result.converged:
                raise ValueError(
                    f"FEA did not converge for load case {result.name!r} (factor {result.factor:g})"
                )
        return {name: results[name] for name in self.params.feamodel.fea_steps_params}

    def _previous_solution(self) -> dict[str, np.ndarray | None] | None:
        """Load previous-iteration coordinates only for fixed-geometry models.

        ``history.iteration`` counts completed iterations and names the most recently saved result.
        Missing load-step files have no initial guess.

        Returns:
            dict[str, np.ndarray | None] | None: Saved generalized coordinates by case, or None for
                variable geometry, the first iteration, or an archive without usable results.
        """
        if any(part.is_variable for part in self.params.geometry.interfaces.values()):
            return None
        if morphopt.controller.history.iteration <= 0:
            return None

        iteration = morphopt.controller.history.iteration
        guesses = {}
        for step_name in self.params.feamodel.fea_steps_params:
            path = (
                morphopt.controller.path_result
                + f"/log/femodel&results/result_{step_name}_iter_{iteration}.tres"
            )
            if not Path(path).is_file():
                guesses[step_name] = None
            else:
                result = torchfea.solver.StaticResult.load(path)
                guesses[step_name] = result.gc.detach().cpu().numpy() if result.converged else None
        return guesses if any(guess is not None for guess in guesses.values()) else None
