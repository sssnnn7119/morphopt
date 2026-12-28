#include "shapeopt/boundary_part.h"
#include "shapeopt/surfaces/cpgeo_surface.h"

#include "utils/logging.h"
#include "utils/tensor.h"
#include "utils/validation.h"

#include <ATen/ATen.h>
#include <algorithm>
#include <random>
#include <map>
#include <span>

namespace morphopt
{
    BoundaryPart::BoundaryPart(std::string p_name, std::string p_exterior, double p_seed, int p_order,
                               std::vector<Instance> p_instances)
        : Part(std::move(p_name), std::move(p_exterior), std::move(p_instances)), m_fea_seed_size(p_seed),
          m_mesh_order(p_order), m_mesh_size(p_seed)
    {
        detail::require(p_seed > 0, "Invalid fea_seed_size");
        detail::require(p_order == 1 || p_order == 2, "Invalid mesh_order");
    }

    void BoundaryPart::add_surface(std::unique_ptr<BaseSurface> p_surface)
    {
        const auto prefix = "surface_" + std::to_string(m_surfaceinterfaces.size());
        detail::require(p_surface && p_surface->m_name == prefix, "Expected surface name: " + prefix);
        m_surface_sets.insert(prefix + "_All");
        m_node_sets.insert(prefix + "_All");
        if (p_surface->has_caps())
        {
            m_node_sets.insert(prefix + "_Bottom");
            m_node_sets.insert(prefix + "_Head");
        }
        m_surfaceinterfaces.push_back(std::move(p_surface));
    }

    void BoundaryPart::add_relation(SurfaceRelationConstraint p_relation)
    {
        const auto &source = *m_surfaceinterfaces.at(p_relation.m_source);
        auto &target = *m_surfaceinterfaces.at(p_relation.m_target);
        const auto *leader = dynamic_cast<const ControlPointSurface *>(&source);
        const auto *follower = dynamic_cast<const ControlPointSurface *>(&target);
        detail::require(!target.m_is_follower && leader && follower && follower->can_follow(*leader),
                        "Invalid follower surface");
        // Every target has one parent. Emit a relation only after its source is available.
        auto pending = m_relations;
        pending.push_back(std::move(p_relation));
        std::vector<SurfaceRelationConstraint> ordered;
        while (!pending.empty())
        {
            const auto root =
                std::ranges::find_if(pending,
                                     [&](const auto &relation)
                                     {
                                         return std::ranges::none_of(pending, [&](const auto &other)
                                                                     { return other.m_target == relation.m_source; });
                                     });
            detail::require(root != pending.end(), "Cyclic surface relation");
            ordered.push_back(std::move(*root));
            pending.erase(root);
        }
        target.m_is_follower = true;
        m_relations = std::move(ordered);
        for (const auto &relation : m_relations)
        {
            const auto &leader = static_cast<const ControlPointSurface &>(*m_surfaceinterfaces[relation.m_source]);
            auto &follower = static_cast<ControlPointSurface &>(*m_surfaceinterfaces[relation.m_target]);
            follower.m_is_updatable = leader.m_is_updatable;
            follower.m_init_size = leader.m_init_size;
            for (const auto *suffix : {"_Bottom", "_Head"})
            {
                if (m_node_sets.contains(leader.m_name + suffix))
                {
                    m_node_sets.insert(follower.m_name + suffix);
                }
                else
                {
                    m_node_sets.erase(follower.m_name + suffix);
                }
            }
        }
    }

    at::Tensor BoundaryPart::obtain_design_sensitivity_vars() const
    {
        std::vector<at::Tensor> controls;
        for (const auto &surface : this->m_surfaceinterfaces)
        {
            // A parsed task can supply material and load variables before any surface is sampled.
            if (surface->m_is_updatable && !surface->m_nodes.empty())
            {
                controls.push_back(surface->control_points());
            }
        }
        return controls.empty() ? at::Tensor{} : at::cat(controls);
    }

    torchfea::api::AssemblyDefinition BoundaryPart::modify_assembly(const at::Tensor &p_design,
                                                                    torchfea::api::AssemblyDefinition p_model) const
    {
        auto nodes = to_aten(p_model.get_part(this->m_name).get_nodes());
        int64_t offset = 0;
        for (const auto &surface : this->m_surfaceinterfaces)
        {
            if (!surface->m_is_updatable || surface->m_nodes.empty())
            {
                continue;
            }
            const auto &design_surface = dynamic_cast<const ControlPointSurface &>(*surface);
            const auto count = design_surface.control_count();
            const auto points = design_surface.map_design_nodes(p_design.narrow(0, offset, count));
            nodes = nodes.index_copy(0, at::tensor(surface->m_volume_ids, at::kLong), points);
            offset += count;
        }
        detail::require(offset == p_design.size(0), "Control count mismatch for " + m_name);
        p_model.set_part_parameters(this->m_name, to_torchfea(nodes));
        return p_model;
    }

    void BoundaryPart::reinitialize(const fs::path &p_folder, int p_step)
    {
        fs::create_directories(p_folder);
        static thread_local std::mt19937 rng(std::random_device{}());
        m_mesh_size = m_fea_seed_size * std::uniform_real_distribution<double>(0.9, 1.1)(rng);
        for (std::size_t i = 0; i < this->m_surfaceinterfaces.size(); ++i)
        {
            const auto &registered = this->m_surfaceinterfaces[i];
            registered->m_volume_ids.clear();
            auto *surface = dynamic_cast<ControlPointSurface *>(registered.get());
            if (!surface || surface->m_is_follower)
            {
                continue;
            }
            fs::path checkpoint;
            if (p_step > 1 && surface->m_nodes.empty())
            {
                checkpoint = p_folder / surface->checkpoint_name(i, p_step - 1);
            }
            surface->reinitialize(checkpoint, m_mesh_size);
        }
        this->update_followers();
        if (p_step == 1)
        {
            this->save(p_folder, 0);
        }
    }

    void BoundaryPart::update_followers()
    {
        for (const auto &relation : this->m_relations)
        {
            const auto &source =
                static_cast<const ControlPointSurface &>(*this->m_surfaceinterfaces[relation.m_source]);
            auto &target = static_cast<ControlPointSurface &>(*this->m_surfaceinterfaces[relation.m_target]);
            target.follow(source, relation);
        }
    }

    void BoundaryPart::save(const fs::path &p_folder, int p_step) const
    {
        for (std::size_t i = 0; i < this->m_surfaceinterfaces.size(); ++i)
        {
            if (const auto *surface = dynamic_cast<const ControlPointSurface *>(this->m_surfaceinterfaces[i].get()))
            {
                surface->save(p_folder / surface->checkpoint_name(i, p_step));
            }
        }
    }

    torchfea::api::MeshData BoundaryPart::mesh_boundary()
    {
        torchfea::api::CADBoundary boundary;
        for (std::size_t i = 0; i < this->m_surfaceinterfaces.size(); ++i)
        {
            auto &surface = *this->m_surfaceinterfaces[i];
            const auto nodes =
                to_torchfea(at::from_blob(surface.m_nodes.data(), {int64_t(surface.m_nodes.size()), 3}, at::kDouble));
            const auto faces =
                to_torchfea(at::from_blob(surface.m_faces.data(), {int64_t(surface.m_faces.size()), 3}, at::kInt));
            const auto set = surface.m_name + "_All";
            if (i == 0)
            {
                boundary.set_exterior(nodes, faces, set.c_str());
            }
            else
            {
                (void)boundary.add_cavity(nodes, faces, set.c_str());
            }
        }
        return boundary.mesh_data(m_mesh_size);
    }

    torchfea::api::PartDefinition BoundaryPart::build_part()
    {
        torchfea::api::MeshData mesh;
        try
        {
            mesh = this->mesh_boundary();
        }
        catch (const torchfea::api::Error &error)
        {
            if (error.status() != TORCHFEA_RUNTIME_ERROR)
            {
                throw;
            }
            bool rebuilt = false;
            for (const auto &shell : this->m_surfaceinterfaces)
            {
                auto *surface = dynamic_cast<CPGEOSurface *>(shell.get());
                if (surface && !surface->m_is_follower)
                {
                    surface->reconstruct();
                    rebuilt = true;
                }
            }
            if (!rebuilt)
            {
                throw;
            }
            this->update_followers();
            log_message("shapeopt.boundary_part",
                        "Retrying meshing after CPGEO reconstruction: " + std::string(error.what()), "WARNING");
            mesh = this->mesh_boundary();
        }
        auto part = mesh.to_part(static_cast<uint8_t>(this->m_mesh_order));
        auto coordinates = to_aten(part.get_nodes());
        const auto nodes = coordinates.accessor<double, 2>();
        for (const auto &surface : this->m_surfaceinterfaces)
        {
            // CAD may reorder vertices. Match each sample to its volume row before binding the end sets.
            const auto selection = to_aten(part.get_node_set(surface->m_name + "_All"));
            const std::span rows(selection.const_data_ptr<int64_t>(), static_cast<std::size_t>(selection.numel()));
            std::map<Point, int64_t> indices;
            for (const auto row : rows)
            {
                indices.emplace(Point{nodes[row][0], nodes[row][1], nodes[row][2]}, row);
            }
            detail::require(indices.size() == surface->m_nodes.size() && indices.size() == rows.size(),
                            "Unexpected CAD node count");
            auto &ids = surface->m_volume_ids;
            ids.clear();
            ids.reserve(rows.size());
            for (const auto &point : surface->m_nodes)
            {
                const auto entry = indices.find(point);
                detail::require(entry != indices.end(), "CAD changed a boundary point");
                ids.push_back(entry->second);
                indices.erase(entry);
            }
            // TorchFEA retains every input triangle vertex. Transfer the matched side coordinates
            // in volume order before it constructs quadratic edge nodes from these corners.
            surface->project_volume_nodes(coordinates);
            if (surface->has_caps())
            {
                const auto caps = surface->cap_nodes();
                part.set_node_set(surface->m_name + "_Bottom", caps[0]);
                part.set_node_set(surface->m_name + "_Head", caps[1]);
            }
        }
        part.set_parameters(to_torchfea(coordinates));
        return part;
    }
}
