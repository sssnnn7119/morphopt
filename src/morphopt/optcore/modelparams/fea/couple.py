import torchfea

from .base_component import BaseFEAComponent


class Couple(BaseFEAComponent):
    """Kinematically couple an instance node set to a reference point."""

    def __init__(self, rp_name: str, instance_name: str, set_nodes_name: str) -> None:
        """Bind a node set to the rigid motion of a reference point.

        Args:
            rp_name (str): Registered reference-point name.
            instance_name (str): Registered Instance name in the assembly.
            set_nodes_name (str): Named node set on the selected instance.

        Returns:
            None.
        """
        self.rp_name = rp_name
        self.instance_name = instance_name
        self.set_nodes_name = set_nodes_name
        super().__init__()

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 0

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the kinematic coupling in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_constraint(
            torchfea.constraints.CoupleDefinition(
                self.instance_name, self.set_nodes_name, self.rp_name
            ),
            name,
        )
