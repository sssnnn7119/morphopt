#pragma once

#include "optcore/modelparams/baseparam.h"
#include "optcore/modelparams/materials/base_material.h"

namespace morphopt
{
    class GeometryParams;

    /// Material interfaces registered on the model geometry.
    class MaterialsParams : public BaseParams<BaseMaterial, std::shared_ptr<BaseMaterial>>
    {
    public:
        /// Register a material under its component name.
        ///
        /// @param[in] p_material Owned material assignment.
        virtual void add_material(std::shared_ptr<BaseMaterial> p_material)
        {
            this->add_interface(std::move(p_material));
        }

        /// Restore updated materials on entry to a resumed run.
        ///
        /// @param[in] p_folder Materials log root.
        /// @param[in] p_step One-based step about to start.
        virtual void reinitialize(const std::filesystem::path &p_folder, int p_step);

        /// Save all updated material fields.
        ///
        /// @param[in] p_folder Materials log root.
        /// @param[in] p_step Completed outer step.
        virtual void save(const std::filesystem::path &p_folder, int p_step) const;

        /// Check that assignments cover the parts without duplicating a block.
        ///
        /// @param[in] p_geometry Geometry containing the target parts.
        virtual void validate(const GeometryParams &p_geometry) const;

        /// Assign all materials to the current mesh.
        ///
        /// @param[in] p_model Assembly definition with registered parts.
        /// @return Assembly with the current material assignments.
        [[nodiscard]] virtual torchfea::api::AssemblyDefinition set_materials(
            torchfea::api::AssemblyDefinition p_model) const;
    };
}
