#pragma once

#include "optcore/modelparams/base_model_component.h"
#include "optcore/modelparams/materials/models.h"

#include <string>

#include <pybind11/pytypes.h>

namespace morphopt
{
    /// Material definition and its target region.
    class BaseMaterial : public BaseModelComponent
    {
    public:
        std::string m_part_name;                                   ///< Part receiving the material.
        std::string m_elementname;                                 ///< Empty for all elements of the part.
        MaterialModels::NeoHookeanLnJParams m_material_parameters; ///< Constitutive parameters.
        double m_density;                                          ///< Mass per unit volume.

        /// Assign material and density before controller initialization.
        ///
        /// @param[in,out] p_fe TorchFEA controller with registered parts.
        virtual void set_materials(const pybind11::object &p_fe) const = 0;

    protected:
        /// Read and validate the material model and target.
        ///
        /// @param[in] p_node Named material node.
        explicit BaseMaterial(const Json &p_node);
    };
}
