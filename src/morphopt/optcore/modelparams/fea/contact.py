import torchfea

from ....constants import CONSTANT
from .base_component import BaseFEAComponent


class Contact(BaseFEAComponent):
    """Declare contact between named surfaces on two assembly instances.

    This declaration has no per-case amplitude parameters. It creates a TorchFEA contact load
    using the supplied penalty-transition settings.
    """

    def __init__(
        self,
        instance_name1: str,
        surface_name1: str,
        instance_name2: str,
        surface_name2: str,
        penalty_threshold_h: float = CONSTANT.KERNEL.FEA.CONTACT_PENALTY_THRESHOLD,
        penalty_distance_f: float = 1e-5,
        penalty_factor_f: float = 40.0,
    ) -> None:
        """Configure contact between two named instance surfaces.

        Args:
            instance_name1 (str): Registered instance on the first contact side.
            surface_name1 (str): Surface set on the first instance.
            instance_name2 (str): Registered instance on the second contact side.
            surface_name2 (str): Surface set on the second instance.
            penalty_threshold_h (float): Interaction cutoff in model length units.
            penalty_distance_f (float): Distance scale of the repulsive force.
            penalty_factor_f (float): Exponent of the repulsive force law.

        Returns:
            None: Stores the surface pair and contact parameters for all load cases.
        """
        super().__init__()
        self.instance_name1 = instance_name1
        self.instance_name2 = instance_name2
        self.surface_name1 = surface_name1
        self.surface_name2 = surface_name2
        self.penalty_threshold_h = float(penalty_threshold_h)
        self.penalty_distance_f = float(penalty_distance_f)
        self.penalty_factor_f = float(penalty_factor_f)

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 0

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the two-surface contact in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(
            torchfea.loads.ContactDefinition(
                self.instance_name1, self.instance_name2, self.surface_name1, self.surface_name2
            ),
            name,
        )

    def load_parameters(self, values: list[float]) -> torchfea.loads.ContactParameters:
        """Build the two-surface contact parameters for one load case.

        Args:
            values (list[float]): Empty list because contact settings are shared by every
                step.

        Returns:
            torchfea.loads.ContactParameters: Native parameters for the selected case.
        """
        return torchfea.loads.ContactParameters(
            self.penalty_distance_f,
            self.penalty_factor_f,
            -0.4,
            -0.85,
            self.penalty_threshold_h,
            0.9,
        )


class SelfContact(BaseFEAComponent):
    """Declare self-contact on one named instance surface.

    This declaration has no per-case amplitude parameters. An omitted threshold retains the
    TorchFEA backend default.
    """

    def __init__(
        self,
        instance_name: str,
        surface_name: str,
        penalty_threshold_h: float | None = None,
    ) -> None:
        """Configure contact between regions of the same surface.

        Args:
            instance_name (str): Registered Instance name in the assembly.
            surface_name (str): Named surface set on the selected instance.
            penalty_threshold_h (float | None): Contact cutoff in model length units.
                None uses the default distance of 1.5.

        Returns:
            None.
        """
        super().__init__()
        self.instance_name = instance_name
        self.surface_name = surface_name
        self.penalty_threshold_h = (
            None if penalty_threshold_h is None else float(penalty_threshold_h)
        )

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 0

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the self-contact in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_load(
            torchfea.loads.ContactSelfDefinition(self.instance_name, self.surface_name), name
        )

    def load_parameters(self, values: list[float]) -> torchfea.loads.ContactSelfParameters:
        """Build the self-contact parameters for one load case.

        Args:
            values (list[float]): Empty list because contact settings are shared by every
                step.

        Returns:
            torchfea.loads.ContactSelfParameters: Native parameters for the selected case.
        """
        return torchfea.loads.ContactSelfParameters(
            1e-5,
            40.0,
            -0.8,
            -0.85,
            1.5 if self.penalty_threshold_h is None else self.penalty_threshold_h,
            0.9,
        )
