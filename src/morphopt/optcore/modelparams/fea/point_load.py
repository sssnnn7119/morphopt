import torchfea

from .base_component import BaseFEAComponent


class ConcentratedForce(BaseFEAComponent):
    """
    Concentrated (point) force load interface.

    Applies a force vector at a reference point (RP).

    Values (list[float], length=3):
    - [0] Fx, [1] Fy, [2] Fz
    """

    def __init__(self, rp_name: str) -> None:
        """Select the reference point that receives the force vector.

        Args:
            rp_name (str): Registered reference-point name.

        Returns:
            None.
        """
        self.rp_name = rp_name
        super().__init__()

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 3

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the concentrated force in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(torchfea.loads.ConcentrateForceDefinition(self.rp_name), name)

    def load_parameters(self, values: list[float]) -> torchfea.loads.ConcentrateForceParameters:
        """Build the concentrated force parameters for one load case.

        Args:
            values (list[float]): Three components of the applied force.

        Returns:
            torchfea.loads.ConcentrateForceParameters: Native parameters for the selected case.
        """
        return torchfea.loads.ConcentrateForceParameters(values)

    @property
    def force(self) -> list[float]:
        """Return the Cartesian force components [Fx, Fy, Fz].

        Returns:
            list[float]: The Cartesian force components [Fx, Fy, Fz].
        """
        return self._values.copy()

    @force.setter
    def force(self, value: list[float]) -> None:
        """Set the Cartesian force components [Fx, Fy, Fz].

        Args:
            value (list[float]): New Cartesian force components [Fx, Fy, Fz].

        Returns:
            None.
        """
        if len(value) != 3:
            raise ValueError("force must be a list of 3 floats [Fx, Fy, Fz].")
        self._values = list(map(float, value))


class ConcentratedMoment(BaseFEAComponent):
    """
    Concentrated (point) moment load interface.

    Applies a moment vector at a reference point (RP).

    Values (list[float], length=3):
    - [0] Mx, [1] My, [2] Mz
    """

    def __init__(self, rp_name: str) -> None:
        """Select the reference point that receives the moment vector.

        Args:
            rp_name (str): Registered reference-point name.

        Returns:
            None.
        """
        super().__init__()
        self.rp_name = rp_name

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 3

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the concentrated moment in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(torchfea.loads.MomentDefinition(self.rp_name), name)

    def load_parameters(self, values: list[float]) -> torchfea.loads.MomentParameters:
        """Build the concentrated moment parameters for one load case.

        Args:
            values (list[float]): Three components of the applied moment.

        Returns:
            torchfea.loads.MomentParameters: Native parameters for the selected case.
        """
        return torchfea.loads.MomentParameters(values)

    @property
    def moment(self) -> list[float]:
        """Return the Cartesian moment components [Mx, My, Mz].

        Returns:
            list[float]: The Cartesian moment components [Mx, My, Mz].
        """
        return self._values.copy()

    @moment.setter
    def moment(self, value: list[float]) -> None:
        """Set the Cartesian moment components [Mx, My, Mz].

        Args:
            value (list[float]): New Cartesian moment components [Mx, My, Mz].

        Returns:
            None.
        """
        if len(value) != 3:
            raise ValueError("moment must be a list of 3 floats [Mx, My, Mz].")
        self._values = list(map(float, value))
