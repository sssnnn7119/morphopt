#pragma once

#include "optcore/modelparams/baseparam.h"
#include "optcore/modelparams/materials/models.h"

#include <filesystem>
#include <string>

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
        /// @param[in] p_model Assembly definition with the current mesh.
        /// @return Assembly with the current material assignments.
        [[nodiscard]] virtual torchfea::api::AssemblyDefinition set_materials(
            torchfea::api::AssemblyDefinition p_model) const
        {
            return this->modify_assembly({}, std::move(p_model));
        }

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

        /// Copy a solid block's connectivity and independent energies without material assignments.
        ///
        /// @param[in] p_block Immutable source block.
        /// @return Mutable block of the original element family.
        [[nodiscard]] static torchfea::api::ElementDefinition copy_mesh(
            const torchfea::api::ElementDefinition &p_block);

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
        /// @param[in] p_law Uniform material law.
        /// @param[in] p_name Material name in the replacement block.
        /// @return Mutable block of the original element family.
        static torchfea::api::ElementDefinition replace_material(const torchfea::api::ElementDefinition &p_block,
                                                                 const torchfea::api::MaterialDefinition &p_law,
                                                                 const std::string &p_name = "material_0");
    };
}
