from copy import deepcopy

import torchfea

from ....constants import CONSTANT
from .base_component import BaseFEAComponent


class BoundaryCondition(BaseFEAComponent):
    """Fix the selected translation degrees of freedom of an instance node set."""

    def __init__(
        self,
        instance_name: str,
        set_nodes_name: str,
        index_dof: list[int] | None = None,
    ) -> None:
        """Choose the constrained translations of a named node set.

        Args:
            instance_name (str): Registered Instance name in the assembly.
            set_nodes_name (str): Named node set on the selected instance.
            index_dof (list[int] | None): Translation indices 0–2. None fixes all translations.

        Returns:
            None.
        """
        self.instance_name = instance_name
        self.set_nodes_name = set_nodes_name
        self.index_dof = list(
            deepcopy(CONSTANT.KERNEL.FEA.DEFAULT_TRANSLATION_DOFS)
            if index_dof is None
            else index_dof
        )
        super().__init__()

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 0

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the nodal boundary condition in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_boundary(
            torchfea.boundarys.BoundaryConditionDefinition(
                self.instance_name, self.set_nodes_name, self.index_dof
            ),
            name,
        )


class ReferencePointBoundaryCondition(BaseFEAComponent):
    """
    Fix selected reference-point degrees of freedom.

    Indices 0–2 select translations and 3–5 select rotations. This component
    has no load-case parameters; the selected degrees of freedom remain fixed.
    """

    def __init__(self, rp_name: str, index_dof: list[int] | None = None) -> None:
        """Choose the constrained translations and rotations of a reference point.

        Args:
            rp_name (str): Registered reference-point name.
            index_dof (list[int] | None): Zero-based degree-of-freedom indices; translations use 0–2
                and reference-point rotations use 3–5.

        Returns:
            None.
        """
        self.rp_name = rp_name
        self.index_dof = list(
            deepcopy(CONSTANT.KERNEL.FEA.DEFAULT_TRANSLATION_DOFS)
            if index_dof is None
            else index_dof
        )
        super().__init__()

    @property
    def num_values(self) -> int:
        """Return the number of load parameters supplied by each load case.

        Returns:
            int: Number of scalar load-case parameters exposed by this component.
        """
        return 0

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """Register the reference-point boundary condition in the TorchFEA model.

        Args:
            fe (torchfea.FEAController): Controller whose assembly definition receives this
                component.
            name (str): Unique component name assigned by FEAParams.

        Returns:
            None: Updates the controller definition in place.
        """
        fe.definition.add_boundary(
            torchfea.boundarys.BoundaryConditionRpDefinition(self.rp_name, self.index_dof), name
        )
