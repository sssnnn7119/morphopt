#pragma once

#include "optcore/modelparams/parts/base_part.h"
#include "shapeopt/surfaces/base_surface.h"
#include "shapeopt/surfaces/control_mesh.h"

#include <pybind11/pytypes.h>

#include <filesystem>
#include <memory>
#include <vector>

namespace morphopt
{
    /// Part generated from a sequence of boundary surfaces.
    class BoundaryPart : public Part
    {
    public:
        std::vector<ControlMesh> m_meshes;                             ///< Live meshes in surface registration order.
        double m_fea_seed_size;                                        ///< Target element size in model units.
        int m_mesh_order;                                              ///< Polynomial order of the volume elements.
        std::vector<std::unique_ptr<BaseSurface>> m_surfaceinterfaces; ///< Surface indices follow declaration order.

        /// Register the boundary surfaces and their named mesh regions.
        ///
        /// @param[in] p_part BoundaryPart task node.
        explicit BoundaryPart(const Json &p_part);

        /// Generate a tetrahedral part and bind its CPGEO boundary nodes.
        ///
        /// @param[in] p_cache Directory for the STL inputs.
        /// @return TorchFEA part with named boundary and end sets.
        pybind11::object build_part(const std::filesystem::path &p_cache) override;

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
    };
}
