#pragma once

#include "optcore/modelparams/baseparam.h"
#include "optcore/modelparams/materials/models.h"

#include <filesystem>
#include <string>

namespace torchfea
{
    struct ElementDefinition;
    struct Element3DDefinition;
}

namespace morphopt
{
    /// Material definition and its target region.
    class BaseMaterial : public BaseModelComponent, public DesignMapping
    {
    public:
        std::string m_part_name;                                  ///< Part receiving the material.
        MaterialModels::MaterialParameters m_material_parameters; ///< Constitutive parameters.
        double m_density;                                         ///< Mass per unit volume.
        std::string m_elementname; ///< Target block or empty for every block on the part.

        /// Assign the material using its current parameters.
        ///
        /// @param[in,out] p_model Assembly definition with the current mesh.
        virtual void set_materials(torchfea::AssemblyDefinition &p_model) const { this->modify_assembly({}, p_model); }

        /// Restore any persistent design state before assembly.
        ///
        /// @param[in] p_folder Directory for this material.
        /// @param[in] p_step One-based step about to start.
        virtual void reinitialize([[maybe_unused]] const std::filesystem::path &p_folder, [[maybe_unused]] int p_step)
        {
        }

        /// Write any persistent design state after the update.
        ///
        /// @param[in] p_folder Directory for this material.
        /// @param[in] p_step Completed outer step.
        virtual void save([[maybe_unused]] const std::filesystem::path &p_folder, [[maybe_unused]] int p_step) const {}

    protected:
        /// Define a material assignment.
        ///
        /// @param[in] p_name Registered material name.
        /// @param[in] p_part Target part name.
        /// @param[in] p_model Elastic moduli in model stress units.
        /// @param[in] p_density Mass per unit volume.
        /// @param[in] p_elementname Optional target element block.
        BaseMaterial(std::string p_name, std::string p_part, MaterialModels::MaterialParameters p_model,
                     double p_density, std::string p_elementname = {});

        /// Rebuild an immutable solid block, replacing only the material assignment.
        ///
        /// @param[in] p_block Original mesh connectivity and independent energies.
        /// @param[in] p_law Optional uniform law. Omit for subsequent region assignments.
        /// @return Mutable block of the original element family.
        static std::shared_ptr<torchfea::Element3DDefinition> replace_material(
            const torchfea::ElementDefinition &p_block,
            const std::shared_ptr<torchfea::MaterialDefinition> &p_law = {});
    };
}
