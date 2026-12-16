import torchfea

from .base_component import BaseFEAComponent


class BodyForce(BaseFEAComponent):
    """
    Body force (Gravity) load interface.

    Values (list[float], length=3):
    - [0] fx
    - [1] fy
    - [2] fz
    """

    def __init__(self, element_name: str, instance_name: str = "final_model"):
        """Select an instance and element block for a distributed body force.

        Args:
            element_name (str): Name of the selected element block.
            instance_name (str): Registered Instance name in the assembly.

        Returns:
            None.
        """
        super().__init__()
        self.instance_name = instance_name
        self.element_name = element_name

    @property
    def force_density(self) -> list[float]:
        """
        Get the force density values.

        Returns:
            list[float]: The force density values [fx, fy, fz].
        """
        return self._values

    @force_density.setter
    def force_density(self, value: list[float]) -> None:
        """Set the force density values.

        Args:
            value (list[float]): The new force density values [fx, fy, fz].

        Returns:
            None.
        """
        if len(value) != 3:
            raise ValueError("Force density must be a list of 3 floats.")
        self._values = [float(v) for v in value]

    @property
    def num_values(self) -> int:
        """
        Get the number of variables.

        Returns:
            int: The number of variables (3 for fx, fy, fz).
        """
        return 3

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the body force in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(
            torchfea.loads.BodyForceDefinition(self.instance_name, self.element_name), name
        )

    def load_parameters(self, values: list[float]) -> torchfea.loads.BodyForceParameters:
        """Build the body force parameters for one load case.

        Args:
            values (list[float]): Force density components along the global axes.

        Returns:
            torchfea.loads.BodyForceParameters: Native parameters for the selected case.
        """
        return torchfea.loads.BodyForceParameters(values)
