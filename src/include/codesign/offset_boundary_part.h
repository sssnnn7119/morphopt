#pragma once

#include "shapeopt/boundary_part.h"

namespace morphopt
{
    /// Boundary part with conforming wedge layers extruded into its cavities.
    class OffsetBoundaryPart : public BoundaryPart
    {
    public:
        const double m_shell_thickness; ///< Total offset from the tetrahedral wall.
        const int m_num_layers;         ///< Number of equal-thickness wedge layers.

        /// Define a lined cavity part before registering its boundary surfaces.
        ///
        /// @param[in] p_name Part registration name.
        /// @param[in] p_exterior Exterior surface name.
        /// @param[in] p_seed Target tetrahedral edge length.
        /// @param[in] p_order Interpolation order for both solid blocks.
        /// @param[in] p_shell_thickness Total offset in model units.
        /// @param[in] p_num_layers Number of wedge layers.
        /// @param[in] p_instances Optional assembly placements.
        OffsetBoundaryPart(std::string p_name, std::string p_exterior, double p_seed, int p_order,
                           double p_shell_thickness = 1., int p_num_layers = 1, std::vector<Instance> p_instances = {});

        /// Register the base surface and any associated offset selections.
        ///
        /// @param[in] p_surface Surface in exterior-first order.
        void add_surface(std::unique_ptr<BaseSurface> p_surface) override;

        /// Connect each cavity's boundary triangles to its successive offset layers.
        ///
        /// @return Tetrahedral core and wedge layers with their named selections.
        [[nodiscard]] torchfea::api::PartDefinition build_part() override;

        /// Re-evaluate wedge coordinates including derivatives of the surface normals.
        ///
        /// @param[in] p_design Differentiable control coordinates of updatable surfaces.
        /// @param[in] p_model Local assembly for the adjoint evaluation.
        /// @return Assembly with the differentiable design applied.
        [[nodiscard]] torchfea::api::AssemblyDefinition modify_assembly(
            const at::Tensor &p_design, torchfea::api::AssemblyDefinition p_model) const override;

    private:
        std::vector<int64_t> m_cavity_ids; ///< Base rows in surface and node sampling order.

        /// Generate the same ordered coordinates for meshing and sensitivity evaluation.
        ///
        /// @param[in] p_nodes Original volume mesh coordinates.
        /// @param[in] p_design Active surface controls, undefined during initial meshing.
        /// @return Volume nodes followed by cavity nodes in layer order.
        at::Tensor append_layers(const at::Tensor &p_nodes, const at::Tensor &p_design) const;
    };
}
