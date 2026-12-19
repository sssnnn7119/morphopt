#include "codesign/offset_boundary_part.h"

#include <part/elements/dimension3/c3d4.h>
#include <part/elements/dimension3/c3d6.h>

#include <cmath>
#include <numeric>

namespace morphopt
{
    OffsetBoundaryPart::OffsetBoundaryPart(std::string p_name, std::string p_exterior, double p_seed, int p_order,
                                           double p_shell_thickness, int p_num_layers,
                                           std::vector<Instance> p_instances)
        : BoundaryPart(std::move(p_name), std::move(p_exterior), p_seed, p_order, std::move(p_instances)),
          m_shell_thickness(p_shell_thickness), m_num_layers(p_num_layers)
    {
        detail::require(std::isfinite(p_shell_thickness) && p_shell_thickness > 0, "Invalid shell_thickness");
        detail::require(p_num_layers > 0, "Invalid num_layers");
    }

    void OffsetBoundaryPart::add_surface(std::unique_ptr<BaseSurface> p_surface)
    {
        BoundaryPart::add_surface(std::move(p_surface));
        if (this->m_surfaceinterfaces.size() > 1)
        {
            const auto name = this->m_surfaceinterfaces.back()->m_name + "_offset";
            this->m_surface_sets.insert(name);
            this->m_node_sets.insert(name);
        }
    }

    at::Tensor OffsetBoundaryPart::append_layers(const at::Tensor &p_nodes, const at::Tensor &p_design) const
    {
        std::vector<at::Tensor> normals;
        int64_t cursor = 0;
        for (std::size_t i = 0; i < this->m_meshes.size(); ++i)
        {
            const auto &mesh = this->m_meshes[i];
            const bool active = p_design.defined() && this->m_surfaceinterfaces[i]->m_is_updatable;
            if (i > 0)
            {
                const auto controls = active ? p_design.narrow(0, cursor, mesh.control_count()) : mesh.control_points();
                normals.push_back(mesh.node_normals(controls));
            }
            if (active)
            {
                cursor += mesh.control_count();
            }
        }
        const auto base = p_nodes.index_select(0, at::tensor(this->m_cavity_ids, at::kLong));
        const auto step = at::cat(normals) * (this->m_shell_thickness / this->m_num_layers);
        const auto depths = at::arange(1, int64_t{this->m_num_layers} + 1, base.options()).view({-1, 1, 1});
        return at::cat({p_nodes, (base + depths * step).flatten(0, 1)});
    }

    torchfea::PartDefinition OffsetBoundaryPart::build_part()
    {
        detail::require(this->m_meshes.size() >= 2, "An offset shell requires at least one cavity");
        auto part = BoundaryPart::build_part();
        const auto count = part.m_parameters.get_node_count();
        std::vector<int64_t> local(count, -1);
        this->m_cavity_ids.clear();
        for (std::size_t i = 1; i < this->m_meshes.size(); ++i)
        {
            for (const auto row : this->m_meshes[i].m_volume_ids)
            {
                local[row] = static_cast<int64_t>(this->m_cavity_ids.size());
                this->m_cavity_ids.push_back(row);
            }
        }
        const auto width = static_cast<int64_t>(this->m_cavity_ids.size());
        part.m_parameters.m_nodes = this->append_layers(part.m_parameters.m_nodes, {});

        // Use the C3D4 face order before TorchFEA promotes shared edges to quadratic nodes.
        const auto &tets = part.get_elements().at("C3D4")->m_elems;
        std::vector<std::vector<int64_t>> wedges;
        for (int layer = 0; layer < this->m_num_layers; ++layer)
        {
            const auto upper = count + width * layer;
            int64_t first_node = upper;
            for (std::size_t i = 1; i < this->m_meshes.size(); ++i)
            {
                const auto &name = this->m_surfaceinterfaces[i]->m_name;
                const auto &groups = part.get_surfaces().at(name + "_All")->m_groups;
                const auto first_element = wedges.size();
                for (const auto &group : groups)
                {
                    const auto face = torchfea::C3D4::m_surface_nodes.at(group.m_face);
                    for (const auto row : group.m_element_indices)
                    {
                        auto &wedge = wedges.emplace_back(6);
                        for (int j = 0; j < 3; ++j)
                        {
                            const auto node = tets[row][face[j]];
                            const auto index = local[node];
                            if (index < 0)
                            {
                                throw std::invalid_argument("Unmapped cavity node on " + name);
                            }
                            wedge[j + 3] = upper + index;
                            wedge[j] = layer == 0 ? node : wedge[j + 3] - width;
                        }
                    }
                }
                if (layer + 1 == this->m_num_layers)
                {
                    std::vector<int64_t> rows(wedges.size() - first_element);
                    std::iota(rows.begin(), rows.end(), static_cast<int64_t>(first_element));
                    std::vector<int64_t> nodes(this->m_meshes[i].m_volume_ids.size());
                    std::iota(nodes.begin(), nodes.end(), first_node);
                    first_node += static_cast<int64_t>(nodes.size());
                    part.add_surface(torchfea::SurfaceDefinition({{"C3D6", std::move(rows), 1}}), name + "_offset");
                    part.add_node_set(std::move(nodes), name + "_offset");
                }
            }
        }
        // Element3D::prepare validates every Jacobian after optional C3D6-to-C3D15 promotion.
        part.add_element(torchfea::C3D6Definition(std::move(wedges)), "C3D6");
        return part;
    }

    void OffsetBoundaryPart::modify_assembly(const at::Tensor &p_design, torchfea::AssemblyDefinition &p_model) const
    {
        BoundaryPart::modify_assembly(p_design, p_model);
        const auto &nodes = p_model.get_parts().at(this->m_name)->m_parameters.m_nodes;
        const auto count = nodes.size(0) - static_cast<int64_t>(this->m_cavity_ids.size()) * this->m_num_layers;
        p_model.set_part_parameters(this->m_name,
                                    torchfea::PartParameters(this->append_layers(nodes.narrow(0, 0, count), p_design)));
    }
}
