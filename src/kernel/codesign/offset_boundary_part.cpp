#include "codesign/offset_boundary_part.h"

#include "utils/tensor.h"
#include "utils/validation.h"

#include <ATen/ATen.h>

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
        for (std::size_t i = 0; i < this->m_surfaceinterfaces.size(); ++i)
        {
            const auto &surface = *this->m_surfaceinterfaces[i];
            const bool active = p_design.defined() && surface.m_is_updatable;
            if (i > 0)
            {
                const auto controls =
                    active ? p_design.narrow(0, cursor, surface.control_count()) : surface.control_points();
                normals.push_back(surface.node_normals(controls));
            }
            if (active)
            {
                cursor += surface.control_count();
            }
        }
        const auto base = p_nodes.index_select(0, at::tensor(this->m_cavity_ids, at::kLong));
        const auto step = at::cat(normals) * (this->m_shell_thickness / this->m_num_layers);
        const auto depths = at::arange(1, int64_t{this->m_num_layers} + 1, base.options()).view({-1, 1, 1});
        return at::cat({p_nodes, (base + depths * step).flatten(0, 1)});
    }

    torchfea::api::PartDefinition OffsetBoundaryPart::build_part()
    {
        detail::require(this->m_surfaceinterfaces.size() >= 2, "An offset shell requires at least one cavity");
        const auto base = BoundaryPart::build_part();
        const auto points = to_aten(base.get_nodes());
        const auto count = points.size(0);
        std::vector<int64_t> local(count, -1);
        this->m_cavity_ids.clear();
        for (std::size_t i = 1; i < this->m_surfaceinterfaces.size(); ++i)
        {
            for (const auto row : this->m_surfaceinterfaces[i]->m_volume_ids)
            {
                local[row] = static_cast<int64_t>(this->m_cavity_ids.size());
                this->m_cavity_ids.push_back(row);
            }
        }
        const auto width = static_cast<int64_t>(this->m_cavity_ids.size());
        // The layer nodes change the size of the reference mesh.
        torchfea::api::PartDefinition part(to_torchfea(this->append_layers(points, {})), base.get_order());
        const auto tetrahedra = base.get_element("C3D4");
        part.set_element("C3D4", tetrahedra);
        for (std::size_t i = 0; i < base.get_node_set_count(); ++i)
        {
            const auto name = base.get_node_set_name(i);
            const auto members = to_aten(base.get_node_set(name));
            part.set_node_set(name, {members.const_data_ptr<int64_t>(), static_cast<std::size_t>(members.numel())});
        }
        for (std::size_t i = 0; i < base.get_surface_count(); ++i)
        {
            const auto name = base.get_surface_name(i);
            part.set_surface(name, base.get_surface(name));
        }

        // Use the C3D4 face order before TorchFEA promotes shared edges to quadratic nodes.
        constexpr std::array<std::array<int, 3>, 4> faces{{{0, 2, 1}, {0, 1, 3}, {1, 2, 3}, {0, 3, 2}}};
        const auto connectivity = to_aten(tetrahedra.get_connectivity());
        const auto tets = connectivity.accessor<int64_t, 2>();
        std::vector<int64_t> wedges;
        for (int layer = 0; layer < this->m_num_layers; ++layer)
        {
            const auto upper = count + width * layer;
            int64_t first_node = upper;
            for (std::size_t i = 1; i < this->m_surfaceinterfaces.size(); ++i)
            {
                const auto &name = this->m_surfaceinterfaces[i]->m_name;
                const auto surface = base.get_surface(name + "_All");
                const auto first_element = wedges.size() / 6;
                for (std::size_t group = 0; group < surface.get_group_count(); ++group)
                {
                    const auto &face = faces.at(surface.get_face(group));
                    const auto indices = to_aten(surface.get_indices(group));
                    const std::span rows(indices.const_data_ptr<int64_t>(), static_cast<std::size_t>(indices.numel()));
                    for (const auto row : rows)
                    {
                        std::array<int64_t, 6> wedge;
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
                        wedges.insert(wedges.end(), wedge.begin(), wedge.end());
                    }
                }
                if (layer + 1 == this->m_num_layers)
                {
                    std::vector<int64_t> rows(wedges.size() / 6 - first_element);
                    std::iota(rows.begin(), rows.end(), static_cast<int64_t>(first_element));
                    std::vector<int64_t> nodes(this->m_surfaceinterfaces[i]->m_volume_ids.size());
                    std::iota(nodes.begin(), nodes.end(), first_node);
                    first_node += static_cast<int64_t>(nodes.size());
                    torchfea::api::SurfaceDefinition offset;
                    offset.add_group("C3D6", rows, 1);
                    part.set_surface(name + "_offset", offset);
                    part.set_node_set(name + "_offset", nodes);
                }
            }
        }
        // Element3D::prepare validates every Jacobian after optional C3D6-to-C3D15 promotion.
        part.set_element("C3D6", torchfea::api::ElementDefinition::c3d6(wedges));
        return part;
    }

    torchfea::api::AssemblyDefinition OffsetBoundaryPart::modify_assembly(
        const at::Tensor &p_design, torchfea::api::AssemblyDefinition p_model) const
    {
        p_model = BoundaryPart::modify_assembly(p_design, std::move(p_model));
        const auto nodes = to_aten(p_model.get_part(this->m_name).get_nodes());
        const auto count = nodes.size(0) - static_cast<int64_t>(this->m_cavity_ids.size()) * this->m_num_layers;
        p_model.set_part_parameters(this->m_name,
                                    to_torchfea(this->append_layers(nodes.narrow(0, 0, count), p_design)));
        return p_model;
    }
}
