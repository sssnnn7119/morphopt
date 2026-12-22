#pragma once

#include "optcore/modelparams/materials/base_material.h"
#include "utils/simp_field.h"

#include <array>

namespace morphopt
{
    /// Spatially varying material parameterized by a clamped B-spline field of density logits.
    class SIMP_BSPFieldMaterials final : public BaseMaterial
    {
    public:
        /// Local B-spline support and integration weights on a fixed mesh.
        struct Samples
        {
            at::Tensor m_indices; ///< Flattened control indices for each point.
            at::Tensor m_weights; ///< Tensor product basis values in support order.
            at::Tensor m_volumes; ///< TorchFEA integration weights by element and Gauss point.

            /// Interpolate field values at the stored points.
            ///
            /// @param[in] p_cps Flattened control logits on the sampling device.
            /// @return Raw logit at each sample.
            [[nodiscard]] at::Tensor evaluate(const at::Tensor &p_cps) const;
        };

        const std::array<double, 6> m_bounding_box; ///< Axis bounds in x, y, z order.
        std::array<int64_t, 3> m_bsp_size;          ///< Control counts along x, y, z.

        /// Create a uniform design field for one solid block.
        ///
        /// @param[in] p_name Registered material name.
        /// @param[in] p_part_name Target part name.
        /// @param[in] p_model Full-density elastic moduli.
        /// @param[in] p_density Mass per unit volume.
        /// @param[in] p_simp_ratio_min Minimum relative stiffness.
        /// @param[in] p_bounding_box Cartesian limits enclosing the mesh.
        /// @param[in] p_simp_field_resolution Nominal control spacing.
        /// @param[in] p_degree Spline degree on each axis.
        /// @param[in] p_initial_ratio Initial raw control logit.
        /// @param[in] p_voidpenalfactor Maximum skew penalty in voids.
        /// @param[in] p_materialpenalty RAMP interpolation coefficient.
        /// @param[in] p_elementname Target block registration name.
        SIMP_BSPFieldMaterials(std::string p_name, std::string p_part_name, MaterialModels::MaterialParameters p_model,
                               double p_density, double p_simp_ratio_min, std::array<double, 6> p_bounding_box,
                               double p_simp_field_resolution, int p_degree, double p_initial_ratio,
                               double p_voidpenalfactor, int p_materialpenalty, std::string p_elementname);

        /// Initialize the field from a saved SIMP archive, retaining the current material law.
        ///
        /// @param[in] p_name Registered material name.
        /// @param[in] p_part_name Target part name.
        /// @param[in] p_model Full-density elastic moduli.
        /// @param[in] p_density Mass per unit volume.
        /// @param[in] p_simp_ratio_min Minimum relative stiffness.
        /// @param[in] p_initial_field NPZ file containing the grid, degree, bounds and control logits.
        /// @param[in] p_voidpenalfactor Maximum skew penalty in voids.
        /// @param[in] p_materialpenalty RAMP interpolation coefficient.
        /// @param[in] p_elementname Target block registration name.
        SIMP_BSPFieldMaterials(std::string p_name, std::string p_part_name, MaterialModels::MaterialParameters p_model,
                               double p_density, double p_simp_ratio_min, const std::filesystem::path &p_initial_field,
                               double p_voidpenalfactor, int p_materialpenalty, std::string p_elementname);

        /// Restore the previous control grid on the first resumed step.
        ///
        /// @param[in] p_folder Material log directory.
        /// @param[in] p_step One-based step about to start.
        void reinitialize(const std::filesystem::path &p_folder, int p_step) override;

        /// Save the current field in the compact material archive format.
        ///
        /// @param[in] p_folder Material log directory.
        /// @param[in] p_step Completed outer step.
        void save(const std::filesystem::path &p_folder, int p_step) const override;

        /// Bind the material law and initialize the quadrature used by the updater.
        ///
        /// @param[in] p_model Assembly definition with the current mesh.
        /// @return Assembly with the current material assignments.
        [[nodiscard]] torchfea::api::AssemblyDefinition set_materials(
            torchfea::api::AssemblyDefinition p_model) const override;

        /// Rebind material ratios to differentiable design coordinates.
        ///
        /// @param[in] p_design Flattened field controls.
        /// @param[in] p_model Local TorchFEA definition for the adjoint.
        /// @return Assembly with the differentiable design applied.
        [[nodiscard]] torchfea::api::AssemblyDefinition modify_assembly(
            const at::Tensor &p_design, torchfea::api::AssemblyDefinition p_model) const override;

        /// Read independent coordinates for the adjoint.
        ///
        /// @return Control logits in x, y, z order with z varying fastest.
        [[nodiscard]] at::Tensor obtain_design_sensitivity_vars() const override { return this->m_cps.clone(); }

        /// Commit a new field after the subproblem.
        ///
        /// @param[in] p_cps Accepted control logits.
        void set_parameters(const at::Tensor &p_cps);

        /// Interpolate the physical stiffness with a positive lower bound.
        ///
        /// @param[in] p_field Raw field values at query points.
        /// @return Stiffness ratios relative to the full material.
        [[nodiscard]] at::Tensor get_material_ratio(const at::Tensor &p_field) const;

        /// Transfer the current integration rule to an updater device.
        ///
        /// @param[in] p_device Device for volume evaluation.
        /// @return Local support and reference integration weights.
        [[nodiscard]] Samples samples(const at::Device &p_device) const;

        /// Read the full-density shear modulus used to scale output.
        ///
        /// @return Full-density shear modulus for Neo-Hookean materials, otherwise one for normalized output.
        [[nodiscard]] double mumax() const;

        /// Sample the modulus for image data and density histograms.
        ///
        /// @return Flat CPU values in VTK order at twice the control resolution.
        [[nodiscard]] at::Tensor density_grid() const;

    private:
        SIMP_BSPFieldMaterials(std::string p_name, std::string p_part_name, MaterialModels::MaterialParameters p_model,
                               double p_density, double p_simp_ratio_min, const detail::SimpField &p_field,
                               double p_voidpenalfactor, int p_materialpenalty, std::string p_elementname);

        const double m_simp_ratio_min;  ///< Relative stiffness floor.
        const int m_degree;             ///< Spline degree.
        const double m_voidpenalfactor; ///< Maximum void penalty.
        const int m_materialpenalty;    ///< RAMP interpolation coefficient.
        at::Tensor m_cps;               ///< Current control logits.
        mutable Samples m_samples;      ///< Reference samples for the current mesh.
        bool m_initialized = false;     ///< Only the first step may read a disk checkpoint.

        /// Validate material interpolation independently of the initial field source.
        void validate_interpolation() const;

        /// Build a local basis for each query point.
        ///
        /// @param[in] p_points Cartesian coordinates with three columns.
        /// @return Sparse interpolation rows in sample order.
        [[nodiscard]] Samples basis(const at::Tensor &p_points) const;

        /// Evaluate the field basis on TorchFEA's native integration rule.
        ///
        /// @param[in] p_part Current mesh, including the requested element order.
        /// @return Interpolation rows and reference volumes.
        [[nodiscard]] Samples quadrature(const torchfea::api::PartDefinition &p_part) const;
    };
}
