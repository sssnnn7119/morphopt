#pragma once

#include "optcore/modelparams/baseparam.h"
#include "optcore/modelparams/materials/base_material.h"

namespace morphopt
{
    class GeometryParams;

    /// Material interfaces registered on the model geometry.
    class MaterialsParams : public BaseParams<BaseMaterial>
    {
    public:
        /// Register a material under its component name.
        ///
        /// @param[in] p_material Owned material assignment.
        void add_material(std::unique_ptr<BaseMaterial> p_material) { add_interface(std::move(p_material)); }

        /// Check that each part has one material.
        ///
        /// @param[in] p_geometry Geometry containing the target parts.
        void validate(const GeometryParams &p_geometry) const;

        /// Assign the constitutive model before controller initialization.
        ///
        /// @param[in,out] p_fe TorchFEA controller with registered parts.
        void set_materials(torchfea::FEAController &p_fe) const;
    };
}
