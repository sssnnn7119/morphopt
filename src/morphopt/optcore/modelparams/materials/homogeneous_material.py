"""Uniform material assignment interface."""

from __future__ import annotations

import torchfea

from .base_material import BaseMaterial
from .models import MaterialModels


class HomogeneousMaterial(BaseMaterial):
    """Assign one uniform TorchFEA material to a Part."""

    def set_materials(self, fe: torchfea.FEAController) -> None:
        """Assign the uniform material and density to target elements.

        Args:
            fe (torchfea.FEAController): TorchFEA controller whose assembly is modified or solved.

        Returns:
            None.
        """
        for _name, elements in self.target_elements(fe.definition):
            elements.delete_material()
            elements.set_materials(MaterialModels.create_material(
                material_parameters=self.material_parameters,
            ))
            elements.density = self.density
