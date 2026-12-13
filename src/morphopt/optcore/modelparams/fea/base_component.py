import numpy as np
import torchfea

from ..base_model_component import BaseModelComponent


class BaseFEAComponent(BaseModelComponent):
    """
    Base class for FEA components.
    This class is not meant to be instantiated directly.
    It provides common load, boundary and contact declaration state.

    all data cannot be cuda tensors
    """

    def __init__(self):
        """Initialize the component and its per-step values.

        Returns:
            None.
        """
        super().__init__()

        self._values: list[float] = np.zeros(self.num_values).tolist()
        """List of fea parameter values."""

        self._name: str = ""
        """Name assigned by the owning FEAParams collection."""

    @property
    def name(self) -> str:
        """Name assigned when this component is registered.

        Returns:
            str: Name assigned when this component is registered.
        """
        if not self._name:
            raise ValueError(
                f"{type(self).__name__} has no name yet; register it with "
                "FEAParams.add_interface(...)."
            )
        return self._name

    @property
    def num_values(self) -> int:
        """
        Get the number of fea variables.

        Returns:
            int: The number of fea variables.
        """
        raise NotImplementedError("This method should be implemented in subclasses.")

    def modify_fea(self, fe: torchfea.FEAController, name: str) -> None:
        """create the object in FEA assembly

        Args:
            fe (torchfea.FEAController): The FEA controller instance.
            name (str): Name identifying the item in its owning collection.

        Returns:
            None.
        """
        raise NotImplementedError("This method should be implemented in subclasses.")

    def load_parameters(self, values: list[float]) -> torchfea.loads.LoadParameters | None:
        """Build the component parameters for one load case.

        Args:
            values (list[float]): Scalar amplitudes registered for this component.

        Returns:
            torchfea.loads.LoadParameters | None: None for components without a load.
        """
        return None
