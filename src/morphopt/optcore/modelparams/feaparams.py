import torchfea

from ...constants import CONSTANT
from .baseparam import BaseParams


class FEAParams(BaseParams):
    """
    Class to handle the loads in the model.
    """

    from .fea import (
        BodyForce,
        BoundaryCondition,
        ReferencePointBoundaryCondition,
        ConcentratedForce,
        ConcentratedMoment,
        Contact,
        SelfContact,
        Couple,
        PenaltyDoF,
        Pressure,
        ReferencePoint,
        SingleDoFJoint,
        SphericalJoint,
        SpringBetweenRPs,
        SpringToGround,
    )

    def __init__(self):
        """Create an empty registry of named load cases.

        Returns:
            None.
        """
        super().__init__()

        self.fea_steps_params: dict[str, dict[str, list[float]]] = {}
        """Named load cases in registration order."""

    def define_steps(self):
        """Configure the amplitude of every load in every load step.

        Returns:
            None.
        """

    def initialize(self, *args: object, **kwargs: object) -> None:
        """Register this model's loads and load steps.

        Args:
            *args: Additional positional arguments accepted by the shared interface.
            **kwargs: Additional keyword arguments accepted by the shared interface.

        Returns:
            None.
        """
        super().initialize(*args, **kwargs)
        if not self.fea_steps_params:
            self.define_steps()

    def add_step(self, name: str, values: dict[str, list[float]] | None = None) -> None:
        """Register a named load case in execution order.

        Args:
            name (str): Name identifying the item in its owning collection.
            values (dict[str, list[float]] | None): Load amplitudes keyed by component name.
                Omitted loads use their component defaults.

        Returns:
            None.
        """
        if (
            not isinstance(name, str)
            or not name.strip()
            or any(char in name for char in ("/", "\\", "\0"))
        ):
            raise ValueError("A load case requires a nonempty string name.")
        if name in self.fea_steps_params:
            raise ValueError(f"Duplicate load case: {name!r}")
        self.fea_steps_params[name] = {
            key: interface._values.copy() for key, interface in self.interfaces.items()
        }
        for load, amplitudes in (values or {}).items():
            self.set_step_params(name, load, amplitudes)

    def set_step_params(self, step_name: str, load_name: str, values: list[float]) -> None:
        """Assign load parameters to a registered named case.

        Args:
            step_name (str): Registered string name of the load case.
            load_name (str): Registered load-component name whose parameters are assigned.
            values (list[float]): Amplitude vector in the selected load’s parameter order.

        Returns:
            None.
        """
        if load_name not in self.interfaces:
            raise KeyError(f"Unknown load: {load_name!r}")
        self.fea_steps_params[step_name][load_name] = list(values)

    @property
    def num_load_steps(self) -> int:
        """
        Get the number of load steps.

        Returns:
            int: The number of load steps.
        """
        return len(self.fea_steps_params)

    def create_fea(self, assembly: torchfea.assembly.AssemblyDefinition) -> torchfea.FEAController:
        """Create a static controller and register the model components.

        Args:
            assembly (torchfea.assembly.AssemblyDefinition): Geometry and instances used by the
                controller.

        Returns:
            torchfea.FEAController: Controller with editable definitions and no scheduled steps.
        """
        fe = torchfea.FEAController(
            assembly,
            torchfea.solver.StaticOptions(tolerance=CONSTANT.KERNEL.SOLVER.STATIC_TOLERANCE_ERROR),
        )
        for name, interface in self.interfaces.items():
            interface.modify_fea(fe, name)
        return fe

    def work_condition(self, step_name: str) -> torchfea.assembly.WorkCondition:
        """Build the absolute load parameters for one named step.

        Args:
            step_name (str): Name registered by add_step.

        Returns:
            torchfea.assembly.WorkCondition: Independent work condition for the TorchFEA solver.
        """
        values = self.fea_steps_params[step_name]
        loads = {}
        for name, interface in self.interfaces.items():
            parameters = interface.load_parameters(values[name])
            if parameters is not None:
                loads[name] = parameters
        return torchfea.assembly.WorkCondition(step_name, loads)
