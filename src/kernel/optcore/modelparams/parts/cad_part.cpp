#include "optcore/modelparams/parts/cad_part.h"

#include <cad/gmsh.h>

#include <set>
#include <string_view>

namespace morphopt
{
    namespace
    {
        /// Rename OCC selections by increasing numeric face tag before order promotion.
        ///
        /// @param[in] p_history CAD operations and meshing controls.
        /// @param[in] p_order Interpolation order, one or two.
        /// @return Definition with C3D4 connectivity and the requested solver interpolation.
        torchfea::PartDefinition mesh_geometry(const torchfea::cad::CADHistory &p_history, int p_order)
        {
            detail::require(p_order == 1 || p_order == 2, "Invalid mesh_order");
#ifdef MORPHOPT_GMSH
            torchfea::cad::GmshSession::set_library(MORPHOPT_GMSH);
#endif
            auto mesh = p_history.mesh_data();
            constexpr std::string_view prefix = "gmsh_surface_";
            std::set<int> tags;
            for (const auto &[name, surface] : mesh.m_surfaces)
            {
                if (name.starts_with(prefix))
                {
                    tags.insert(std::stoi(name.substr(prefix.size())));
                }
            }
            std::size_t index = 0;
            for (int tag : tags)
            {
                const auto suffix = std::to_string(tag);
                const auto face = "face_" + std::to_string(index++);
                auto surface = mesh.m_surfaces.extract("gmsh_surface_" + suffix);
                auto nodes = mesh.m_node_sets.extract("gmsh_nodes_" + suffix);
                detail::require(surface && nodes, "Missing CAD selection for OCC face " + suffix);
                surface.key() = face;
                nodes.key() = face + "_nodes";
                detail::require(mesh.m_surfaces.insert(std::move(surface)).inserted &&
                                    mesh.m_node_sets.insert(std::move(nodes)).inserted,
                                "Duplicate CAD selection for " + face);
            }
            return mesh.to_part(static_cast<uint8_t>(p_order));
        }
    }

    CADPart::CADPart(std::string p_name, const torchfea::cad::CADHistory &p_history, int p_order,
                     std::vector<Instance> p_instances)
        : FixedPart(std::move(p_name), p_history.m_exterior_surface, std::move(p_instances),
                    mesh_geometry(p_history, p_order))
    {
    }
}
