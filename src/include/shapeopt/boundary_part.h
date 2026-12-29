#pragma once

#include "optcore/modelparams/parts/base_part.h"
#include "shapeopt/surfaces/base_surface.h"
#include "shapeopt/surfaces/base_constraints.h"

#include <torchfea.hpp>

#include <filesystem>
#include <memory>
#include <vector>

namespace morphopt
{
    /// Part generated from a sequence of boundary surfaces.
    class BoundaryPart : public Part, public DesignMapping
    {
    public:
        void initialize() override
        {
            Part::initialize();
            define_surfaces();
        }

        /// Declare the outer wall first, followed by the cavity surfaces.
        virtual void define_surfaces() {}

        double m_fea_seed_size;                                        ///< Target element size in model units.
        int m_mesh_order;                                              ///< Polynomial order of the volume elements.
        std::vector<std::shared_ptr<BaseSurface>> m_surfaceinterfaces; ///< Surface indices follow declaration order.

        std::vector<SurfaceRelationConstraint> m_relations; ///< Rigid surface copies, in dependency order.

        /// Bind one follower to a source with the same parameterization.
        ///
        /// @param[in] p_relation Rigid transformation in part coordinates.
        virtual void add_relation(SurfaceRelationConstraint p_relation);

        /// Create a boundary part before adding its surfaces.
        ///
        /// @param[in] p_name Part name.
        /// @param[in] p_exterior Exterior surface set.
        /// @param[in] p_seed Target tetrahedron size.
        /// @param[in] p_order Volume mesh order.
        /// @param[in] p_instances Optional assembly placements.
        BoundaryPart(std::string p_name, std::string p_exterior, double p_seed, int p_order,
                     std::vector<Instance> p_instances = {});

        /// Register a boundary and its named mesh regions in declaration order.
        ///
        /// @param[in] p_surface Owned boundary definition.
        virtual void add_surface(std::unique_ptr<BaseSurface> p_surface);

        /// Generate a tetrahedral part and bind its boundary nodes.
        ///
        /// @return Tetrahedral mesh with the registered surface and end selections.
        [[nodiscard]] torchfea::api::PartDefinition build_part() override;

        /// Read design coordinates at the current equilibrium.
        /// @return Active parameters in component order.
        at::Tensor obtain_design_sensitivity_vars() const override;

        /// Reconnect this component to the differentiable design.
        /// @param[in] p_design Current component coordinates.
        /// @param[in] p_model Local adjoint model.
        /// @return Assembly with the differentiable design applied.
        [[nodiscard]] torchfea::api::AssemblyDefinition modify_assembly(
            const at::Tensor &p_design, torchfea::api::AssemblyDefinition p_model) const override;

        /// Initialize, restore or refresh geometry for the next solve.
        ///
        /// @param[in] p_folder Geometry archive for this part.
        /// @param[in] p_step One-based iteration about to start.
        void reinitialize(const std::filesystem::path &p_folder, int p_step) override;

        /// Save the accepted geometry of this part.
        ///
        /// @param[in] p_folder Geometry archive for this part.
        /// @param[in] p_step Completed iteration.
        void save(const std::filesystem::path &p_folder, int p_step) const override;

    private:
        /// Propagate new control nets and boundary samples in dependency order.
        void update_followers();

        /// Mesh the current exterior and cavities together.
        [[nodiscard]] torchfea::api::MeshData mesh_boundary();

        double m_mesh_size; ///< One sampled FE spacing shared by the BRep faces and volume.
    };
}
