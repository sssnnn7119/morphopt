import torchfea

from .base_component import BaseFEAComponent


class ReferencePoint(BaseFEAComponent):
    """Register a reference point at the specified global coordinates."""

    def __init__(self, rp_location: list[float]) -> None:
        """Set the undeformed reference-point position in global coordinates.

        Args:
            rp_location (list[float]): Reference-point Cartesian coordinates [x, y, z] in model
                length units.

        Returns:
            None.
        """
        self.rp_location = rp_location
        super().__init__()

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 0

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the reference point in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_reference_point(
            torchfea.assembly.ReferencePointDefinition(
                torchfea.assembly.ReferencePointParameters(self.rp_location)
            ),
            name,
        )
