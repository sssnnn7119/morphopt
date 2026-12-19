#pragma once

#include "optcore/modelparams/fea/base_component.h"

#include <array>

namespace morphopt
{
    /// Rigid reference point in assembly coordinates.
    class ReferencePoint : public BaseFEAComponent
    {
    public:
        std::array<double, 3> m_rp_location; ///< XYZ coordinates in model units.

        /// Read the ReferencePoint definition.
        ///
        /// @param[in] p_node Named FEA component node.
        explicit ReferencePoint(const Json &p_node);

        /// Register the ReferencePoint definition under its task name.
        ///
        /// @param[in,out] p_fe Controller receiving the definition.
        void modify_fea(torchfea::FEAController &p_fe) const override;
    };
}
