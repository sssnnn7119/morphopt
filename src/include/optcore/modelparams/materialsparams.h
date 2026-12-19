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
        /// Validate assignment coverage and register material definitions.
        ///
        /// @param[in] p_materials Materials node.
        /// @param[in] p_geometry Geometry containing the target parts.
        MaterialsParams(const Json &p_materials, const GeometryParams &p_geometry);

        /// Assign the constitutive model before controller initialization.
        ///
        /// @param[in,out] p_fe TorchFEA controller with registered parts.
        void set_materials(torchfea::FEAController &p_fe) const;
    };
}
