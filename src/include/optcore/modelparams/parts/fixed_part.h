#pragma once

#include "optcore/modelparams/parts/base_part.h"

namespace morphopt
{
    /// Immutable source mesh reused across all outer optimization steps.
    class FixedPart : public Part
    {
    public:
        /// Copy the cached definition for the current finite-element assembly.
        ///
        /// @return Independent mesh retaining the original selections and interpolation order.
        [[nodiscard]] torchfea::api::PartDefinition build_part() override
        {
            return this->m_source.get_part(this->m_name);
        }

        /// Reuse the immutable source geometry without loading a design checkpoint.
        ///
        /// @param[in] p_folder Unused geometry archive.
        /// @param[in] p_step One-based outer step.
        void reinitialize([[maybe_unused]] const std::filesystem::path &p_folder, [[maybe_unused]] int p_step) override
        {
        }

        /// Leave serialization of the fixed mesh to the TorchFEA model archive.
        ///
        /// @param[in] p_folder Unused geometry archive.
        /// @param[in] p_step One-based completed step.
        void save([[maybe_unused]] const std::filesystem::path &p_folder, [[maybe_unused]] int p_step) const override {}

    protected:
        using Part::Part;

        /// Cache a generated mesh and expose its sets before load validation.
        void set_mesh(torchfea::api::PartDefinition p_mesh);

        /// Retain the reference mesh and register its named selections.
        ///
        /// @param[in] p_name Part registration name.
        /// @param[in] p_exterior Exterior surface name.
        /// @param[in] p_instances Assembly placements.
        /// @param[in] p_mesh Initial linear connectivity and interpolation order.
        FixedPart(std::string p_name, std::string p_exterior, std::vector<Instance> p_instances,
                  torchfea::api::PartDefinition p_mesh);

    private:
        torchfea::api::AssemblyDefinition m_source; ///< TorchFEA owns the source mesh and copies it on extraction.
    };
}
