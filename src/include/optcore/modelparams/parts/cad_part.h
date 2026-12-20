#pragma once

#include "optcore/modelparams/parts/fixed_part.h"

namespace morphopt
{
    /// Fixed tetrahedral mesh generated from an ordered TorchFEA CAD history.
    class CADPart : public FixedPart
    {
    public:
        /// Replay the operations once and retain the mesh with stable face names.
        ///
        /// @param[in] p_name Part registration name.
        /// @param[in] p_history CAD operations, mesh spacing and exterior selection.
        /// @param[in] p_order Interpolation order, one or two.
        /// @param[in] p_instances Assembly placements, defaulting to the identity.
        /// @param[in] p_exterior Exterior selection named by the CAD history.
        CADPart(std::string p_name, const torchfea::api::CADHistory &p_history, int p_order,
                std::vector<Instance> p_instances = {}, std::string p_exterior = "extern");
    };
}
