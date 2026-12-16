import torchfea

from .base_component import BaseFEAComponent


class SpringToGround(BaseFEAComponent):
    """
    Nonlinear axial spring connecting a reference point to a fixed ground point.
    Values order (5 floats): [k, L0, Px, Py, Pz]
            k: stiffness
            L0: rest length
            P*: ground point coordinates
    """

    def __init__(self, rp_name: str) -> None:
        """Connect a reference point to a fixed anchor with a spring.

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
        return 5

    # Convenience accessors
    @property
    def k(self) -> float:
        """Return the spring stiffness coefficient.

        Returns:
            float: The spring stiffness coefficient.
        """
        return float(self._values[0])

    @k.setter
    def k(self, value: float) -> None:
        """Set the spring stiffness coefficient.

        Args:
            value (float): New spring stiffness coefficient.

        Returns:
            None.
        """
        self._values[0] = float(value)

    @property
    def rest_length(self) -> float:
        """Return the undeformed spring length in model length units.

        Returns:
            float: The undeformed spring length in model length units.
        """
        return float(self._values[1])

    @rest_length.setter
    def rest_length(self, value: float) -> None:
        """Set the undeformed spring length in model length units.

        Args:
            value (float): New undeformed spring length in model length units.

        Returns:
            None.
        """
        self._values[1] = float(value)

    @property
    def point(self) -> list[float]:
        """Return the ground-anchor coordinates [x, y, z] in model length units.

        Returns:
            list[float]: The ground-anchor coordinates [x, y, z] in model length units.
        """
        return [float(self._values[2]), float(self._values[3]), float(self._values[4])]

    @point.setter
    def point(self, value: list[float]) -> None:
        """Set the ground-anchor coordinates [x, y, z] in model length units.

        Args:
            value (list[float]): New ground-anchor coordinates [x, y, z] in model length units.

        Returns:
            None.
        """
        if len(value) != 3:
            raise ValueError("point must be a list of 3 floats [x, y, z].")
        self._values[2:5] = [float(value[0]), float(value[1]), float(value[2])]

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the ground spring in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(torchfea.loads.SpringRpPointDefinition(self.rp_name), name)

    def load_parameters(self, values: list[float]) -> torchfea.loads.SpringRpPointParameters:
        """Build the ground spring parameters for one load case.

        Args:
            values (list[float]): Stiffness, rest length and three anchor coordinates.

        Returns:
            torchfea.loads.SpringRpPointParameters: Native parameters for the selected case.
        """
        return torchfea.loads.SpringRpPointParameters(values[0], values[2:5], values[1])


class SpringBetweenRPs(BaseFEAComponent):
    """
    Nonlinear axial spring connecting two reference points (RP-RP).

    Values order (2 floats): [k, L0]
      - k: stiffness
      - L0: rest length
    """

    def __init__(self, rp_name1: str, rp_name2: str) -> None:
        """Connect two reference points with a spring.

        Args:
            rp_name1 (str): Registered reference-point name at the first spring endpoint.
            rp_name2 (str): Registered reference-point name at the second spring endpoint.

        Returns:
            None.
        """
        self.rp_name1 = rp_name1
        self.rp_name2 = rp_name2
        super().__init__()

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 2

    @property
    def k(self) -> float:
        """Return the spring stiffness coefficient.

        Returns:
            float: The spring stiffness coefficient.
        """
        return float(self._values[0])

    @k.setter
    def k(self, value: float) -> None:
        """Set the spring stiffness coefficient.

        Args:
            value (float): New spring stiffness coefficient.

        Returns:
            None.
        """
        self._values[0] = float(value)

    @property
    def rest_length(self) -> float:
        """Return the undeformed spring length in model length units.

        Returns:
            float: The undeformed spring length in model length units.
        """
        return float(self._values[1])

    @rest_length.setter
    def rest_length(self, value: float) -> None:
        """Set the undeformed spring length in model length units.

        Args:
            value (float): New undeformed spring length in model length units.

        Returns:
            None.
        """
        self._values[1] = float(value)

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the reference-point spring in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(
            torchfea.loads.SpringRpRpDefinition(self.rp_name1, self.rp_name2), name
        )

    def load_parameters(self, values: list[float]) -> torchfea.loads.SpringRpRpParameters:
        """Build the reference-point spring parameters for one load case.

        Args:
            values (list[float]): Stiffness and rest length.

        Returns:
            torchfea.loads.SpringRpRpParameters: Native parameters for the selected case.
        """
        return torchfea.loads.SpringRpRpParameters(*values)


class PenaltyDoF(BaseFEAComponent):
    """
    Quadratic penalty load on a single DoF of an object's RGC segment.

    Values order (2 floats): [k, target]
      - k: penalty coefficient
      - target: desired value of the selected DoF
    """

    def __init__(self, obj_name: str, s: int, obj_type: str = "auto") -> None:
        """Apply a quadratic penalty to one local degree of freedom.

        Args:
            obj_name (str): Registered instance or reference-point name.
            s (int): Zero-based degree-of-freedom index local to the target.
            obj_type (str): Target kind, one of "auto", "instance" or "rp".

        Returns:
            None.
        """
        self.obj_name = obj_name
        self.s = int(s)
        self.obj_type = obj_type
        super().__init__()

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 2

    @property
    def k(self) -> float:
        """Return the penalty coefficient applied to the selected degree of freedom.

        Returns:
            float: The penalty coefficient applied to the selected degree of freedom.
        """
        return float(self._values[0])

    @k.setter
    def k(self, value: float) -> None:
        """Set the penalty coefficient applied to the selected degree of freedom.

        Args:
            value (float): New penalty coefficient applied to the selected degree of freedom.

        Returns:
            None.
        """
        self._values[0] = float(value)

    @property
    def target(self) -> float:
        """Return the prescribed generalized displacement of the constrained degree of freedom.

        Returns:
            float: The prescribed generalized displacement of the constrained degree of freedom.
        """
        return float(self._values[1])

    @target.setter
    def target(self, value: float) -> None:
        """Set the prescribed generalized displacement of the constrained degree of freedom.

        Args:
            value (float): New prescribed generalized displacement of the constrained degree of
                freedom.

        Returns:
            None.
        """
        self._values[1] = float(value)

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the degree-of-freedom penalty in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(
            torchfea.loads.PenaltyDofDefinition(self.obj_name, self.s, self.obj_type), name
        )

    def load_parameters(self, values: list[float]) -> torchfea.loads.PenaltyDofParameters:
        """Build the degree-of-freedom penalty parameters for one load case.

        Args:
            values (list[float]): Penalty stiffness and target displacement.

        Returns:
            torchfea.loads.PenaltyDofParameters: Native parameters for the selected case.
        """
        return torchfea.loads.PenaltyDofParameters(*values)
