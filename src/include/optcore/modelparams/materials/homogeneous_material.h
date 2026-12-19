#pragma once

#include "optcore/modelparams/materials/base_material.h"

namespace morphopt
{
    /// One constitutive model applied uniformly to a part.
    class HomogeneousMaterial : public BaseMaterial
    {
    public:
        /// Restrict the bending example to whole-part assignments.
        ///
        /// @param[in] p_node Named material node.
        explicit HomogeneousMaterial(const Json &p_node) : BaseMaterial(p_node)
        {
            detail::require(this->m_elementname.empty(), "Only whole-part materials are supported");
        }

        /// Assign the constitutive model before controller initialization.
        ///
        /// @param[in,out] p_fe TorchFEA controller with registered parts.
        void set_materials(torchfea::FEAController &p_fe) const override;
    };
}
