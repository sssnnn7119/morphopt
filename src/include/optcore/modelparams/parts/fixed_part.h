#pragma once

#include "optcore/modelparams/parts/base_part.h"

namespace morphopt
{
    /// Immutable source mesh reused across all outer optimization steps.
    class FixedPart : public Part
    {
    public:
        /// Access the cached mesh and named selections before material assignment.
        ///
        /// @return Mesh owned by this part.
        [[nodiscard]] const torchfea::PartDefinition &get_part() const { return this->m_mesh; }

        /// Copy the cached definition for the current finite-element assembly.
        ///
        /// @return Mesh whose material assignments may be changed independently.
        torchfea::PartDefinition build_part() override { return this->m_mesh; }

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
        /// Retain the reference mesh and register its named selections.
        ///
        /// @param[in] p_name Part registration name.
        /// @param[in] p_exterior Exterior surface name.
        /// @param[in] p_instances Assembly placements.
        /// @param[in] p_mesh Initial linear connectivity and interpolation order.
        FixedPart(std::string p_name, std::string p_exterior, std::vector<Instance> p_instances,
                  torchfea::PartDefinition p_mesh);

    private:
        const torchfea::PartDefinition m_mesh; ///< Unmodified mesh definition shared by all instances.
    };
}
