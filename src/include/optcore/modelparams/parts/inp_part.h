#pragma once

#include "optcore/modelparams/parts/fixed_part.h"

namespace morphopt
{
    /// Fixed mesh selected from a native TorchFEA Abaqus import.
    class INPPart : public FixedPart
    {
    public:
        /// Import one part and ignore placements defined by the input deck.
        ///
        /// @param[in] p_name Part registration name in the optimization model.
        /// @param[in] p_exterior Exterior surface, defaulting to the generated part exterior.
        /// @param[in] p_mesh_file Abaqus input deck.
        /// @param[in] p_inp_part_name Source name, optional for a file containing exactly one part.
        /// @param[in] p_instances Assembly placements, defaulting to the identity.
        INPPart(std::string p_name, std::string p_exterior, const std::filesystem::path &p_mesh_file,
                const std::string &p_inp_part_name = {}, std::vector<Instance> p_instances = {});
    };
}
