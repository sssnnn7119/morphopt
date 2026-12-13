"""TorchFEA penalty joints connecting two six-DoF reference points."""

import torchfea

from ....constants import CONSTANT
from .base_component import BaseFEAComponent


class _ReferencePointJoint(BaseFEAComponent):
    """Register the two endpoints and apply the common per-case joint parameters."""

    default_values = CONSTANT.KERNEL.FEA.SPHERICAL_JOINT_VALUES

    def __init__(self, rp_name1: str, rp_name2: str) -> None:
        """Connect two distinct reference points.

        Args:
            rp_name1 (str): Reference point carrying the joint's local frame.
            rp_name2 (str): Reference point whose relative motion is constrained.

        Returns:
            None.
        """
        super().__init__()
        self.rp_name1 = rp_name1
        self.rp_name2 = rp_name2
        self._values = list(self.default_values)

    @property
    def num_values(self) -> int:
        """Count the scalar joint parameters supplied for one load case.

        Returns:
            int: Length of the joint's default parameter vector.
        """
        return len(self.default_values)


class SphericalJoint(_ReferencePointJoint):
    """Constrain relative translation at a point and allow all relative rotations.

    Load-case values are [k, x, y, z], with positive penalty stiffness k.
    """

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the spherical joint in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(
            torchfea.loads.SphericalJointDefinition(self.rp_name1, self.rp_name2), name
        )

    def load_parameters(self, values: list[float]) -> torchfea.loads.SphericalJointParameters:
        """Build the spherical joint parameters for one load case.

        Args:
            values (list[float]): Stiffness and three connection-point coordinates.

        Returns:
            torchfea.loads.SphericalJointParameters: Native parameters for the selected case.
        """
        return torchfea.loads.SphericalJointParameters(values[0], values[1:4])


class SingleDoFJoint(_ReferencePointJoint):
    """Allow one relative motion in RP 1's frame and penalize the other five.

    Load-case values are [k, x, y, z, tx, ty, tz, rx, ry, rz]. The final
    six entries specify a nonzero free direction, initially in global axes.
    """

    default_values = CONSTANT.KERNEL.FEA.SINGLE_DOF_JOINT_VALUES

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the single-degree-of-freedom joint in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(
            torchfea.loads.SingleDoFJointDefinition(self.rp_name1, self.rp_name2), name
        )

    def load_parameters(self, values: list[float]) -> torchfea.loads.SingleDoFJointParameters:
        """Build the single-degree-of-freedom joint parameters for one load case.

        Args:
            values (list[float]): Stiffness, three connection-point coordinates and six free-
                direction components.

        Returns:
            torchfea.loads.SingleDoFJointParameters: Native parameters for the selected case.
        """
        return torchfea.loads.SingleDoFJointParameters(values[0], values[1:4], values[4:])
