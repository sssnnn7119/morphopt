#include "optcore/modelparams/parts/cad_part.h"

#include "utils/tensor.h"
#include "utils/validation.h"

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
        torchfea::api::PartDefinition mesh_geometry(const torchfea::api::CADHistory &p_history, int p_order)
        {
            detail::require(p_order == 1 || p_order == 2, "Invalid mesh_order");
            auto part = p_history.mesh_data().to_part(static_cast<uint8_t>(p_order));
            constexpr std::string_view prefix = "gmsh_surface_";
            std::set<int> tags;
            for (std::size_t i = 0; i < part.get_surface_count(); ++i)
            {
                const auto name = part.get_surface_name(i);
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
                const auto surface = "gmsh_surface_" + suffix;
                const auto nodes = "gmsh_nodes_" + suffix;
                const auto rows = to_aten(part.get_node_set(nodes));
                part.set_surface(face, part.get_surface(surface));
                part.set_node_set(face + "_nodes",
                                  {rows.const_data_ptr<int64_t>(), static_cast<std::size_t>(rows.numel())});
                part.delete_surface(surface);
                part.delete_node_set(nodes);
            }
            return part;
        }
    }

    CADPart::CADPart(std::string p_name, const torchfea::api::CADHistory &p_history, int p_order,
                     std::vector<Instance> p_instances, std::string p_exterior)
        : FixedPart(std::move(p_name), std::move(p_exterior), std::move(p_instances))
    {
        set_history(p_history, p_order);
    }

    void CADPart::set_history(const torchfea::api::CADHistory &p_history, int p_order)
    {
        auto mesh = mesh_geometry(p_history, p_order);
        define_mesh_sets(mesh);
        set_mesh(std::move(mesh));
    }
}
