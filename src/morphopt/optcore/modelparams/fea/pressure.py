import torchfea

from .base_component import BaseFEAComponent


class Pressure(BaseFEAComponent):
    """
    Surface pressure load interface.

    Values (list[float], length=1):
    - [0] pressure (scalar)
    """

    def __init__(self, surface_name: str, instance_name: str = "final_model"):
        """Select an instance surface for the pressure load.

        Args:
            surface_name (str): Named surface set on the selected instance.
            instance_name (str): Registered Instance name in the assembly.

        Returns:
            None.
        """
        super().__init__()
        self.instance_name = instance_name
        """
        instance_name: The name of the instance.
        """
        self.surface_name = surface_name
        """
        surface_name: The name of the surface.
        """

    @property
    def pressure(self) -> float:
        """
        Read the default surface pressure.

        Returns:
            float: Pressure applied when a load case omits this component.
        """
        return float(self._values[0])

    @pressure.setter
    def pressure(self, value: float) -> None:
        """Set the pressure values.

        Args:
            value (float): The new pressure value.

        Returns:
            None.
        """
        self._values = [float(value)]

    @property
    def num_values(self) -> int:
        """
        Get the number of pressure variables.

        Returns:
            int: The number of pressure variables.
        """
        return 1

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the surface pressure in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(
            torchfea.loads.PressureDefinition(self.instance_name, self.surface_name), name
        )

    def load_parameters(self, values: list[float]) -> torchfea.loads.PressureParameters:
        """Build the surface pressure parameters for one load case.

        Args:
            values (list[float]): One pressure amplitude.

        Returns:
            torchfea.loads.PressureParameters: Native parameters for the selected case.
        """
        return torchfea.loads.PressureParameters(values[0])
