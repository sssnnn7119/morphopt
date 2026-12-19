#pragma once

#include "optcore/modelparams/base_model_component.h"
#include "optcore/modelparams/materials/models.h"

#include <string>

#include <controller.h>

namespace morphopt
{
    /// Material definition and its target region.
    class BaseMaterial : public BaseModelComponent
    {
    public:
        std::string m_part_name;                                   ///< Part receiving the material.
        MaterialModels::NeoHookeanLnJParams m_material_parameters; ///< Constitutive parameters.
        double m_density;                                          ///< Mass per unit volume.

        /// Assign the constitutive model before controller initialization.
        ///
        /// @param[in,out] p_fe TorchFEA controller with registered parts.
        virtual void set_materials(torchfea::FEAController &p_fe) const = 0;

    protected:
        /// Define a whole-part material.
        ///
        /// @param[in] p_name Registered material name.
        /// @param[in] p_part Target part name.
        /// @param[in] p_model Elastic moduli in model stress units.
        /// @param[in] p_density Mass per unit volume.
        BaseMaterial(std::string p_name, std::string p_part, MaterialModels::NeoHookeanLnJParams p_model,
                     double p_density);
    };
}
