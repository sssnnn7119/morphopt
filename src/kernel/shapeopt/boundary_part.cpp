#include "shapeopt/boundary_part.h"

#include "shapeopt/surfaces/control_mesh.h"

#include <cad/boundary.h>
#include <random>
#include <map>
#include <set>

namespace morphopt
{
    BoundaryPart::BoundaryPart(const Json &p_part) : Part(p_part, "surface")
    {
        using namespace detail;
        const auto &settings = p_part.at("params");
        this->m_fea_seed_size = positive(settings, "fea_seed_size");
        this->m_mesh_order = count(settings, "mesh_order");
        require(this->m_mesh_order == 1, "Only linear volume meshes are defined");
        for (const auto &child : p_part.at("children"))
        {
            if (child.at("kind") != "surface")
            {
                continue;
            }
            const auto &params = child.at("params");
            const auto type = text(params, "type");
            require(type == "cpgeo_cylinder", "Unsupported surface: " + type);
            const auto prefix = "surface_" + std::to_string(this->m_surfaceinterfaces.size());
            auto surface = std::make_unique<CPGEOSurface>(prefix, params);
            this->m_surface_sets.insert(prefix + "_All");
            if (surface->m_fix_end_caps)
            {
                this->m_node_sets.insert(prefix + "_Bottom");
                this->m_node_sets.insert(prefix + "_Head");
            }
            this->m_surfaceinterfaces.push_back(std::move(surface));
        }
        require(this->m_surface_sets.contains(this->m_exterior_surface), "Unknown exterior_surface");
    }

    void BoundaryPart::reinitialize(const fs::path &p_folder, int p_step)
    {
        fs::create_directories(p_folder);
        for (std::size_t i = 0; i < this->m_surfaceinterfaces.size(); ++i)
        {
            const auto &spec = dynamic_cast<const CPGEOSurface &>(*this->m_surfaceinterfaces[i]);
            const auto stem = "Surface-" + std::to_string(i) + "_iter-";
            if (i < this->m_meshes.size())
            {
                this->m_meshes[i].reinitialize(spec);
                continue;
            }
            fs::path checkpoint;
            if (p_step > 1)
            {
                checkpoint = p_folder / (stem + std::to_string(p_step - 1) + ".npz");
            }
            auto &mesh = this->m_meshes.emplace_back(spec, checkpoint);
            if (p_step == 1)
            {
                mesh.save(p_folder / (stem + "0.npz"));
            }
        }
    }

    void BoundaryPart::save(const fs::path &p_folder, int p_step) const
    {
        for (std::size_t i = 0; i < this->m_meshes.size(); ++i)
        {
            this->m_meshes[i].save(p_folder /
                                   ("Surface-" + std::to_string(i) + "_iter-" + std::to_string(p_step) + ".npz"));
        }
    }

    namespace
    {
        /// Bind the unmodified CAD boundary and find the two fixed end regions.
        /// @param[in,out] p_mesh Surface with volume correspondence to populate.
        /// @param[in] p_surface Cylinder definition.
        /// @param[in,out] p_part Meshed TorchFEA definition.
        void bind_nodes(ControlMesh &p_mesh, const CPGEOSurface &p_surface, torchfea::PartDefinition &p_part)
        {
            const auto &rows = p_part.get_node_sets().at(p_surface.m_name + "_All");
            const auto nodes = p_part.m_parameters.m_nodes.accessor<double, 2>();
            std::map<Point, int64_t> indices;
            for (auto row : rows)
            {
                Point point{nodes[row][0], nodes[row][1], nodes[row][2]};
                indices.emplace(point, row);
            }
            detail::require(indices.size() == p_mesh.m_nodes.size() && indices.size() == rows.size(),
                            "Unexpected CAD node count");
            p_mesh.m_volume_ids.clear();
            for (const auto &point : p_mesh.m_nodes)
            {
                auto entry = indices.find(point);
                detail::require(entry != indices.end(), "CAD changed a boundary point");
                p_mesh.m_volume_ids.push_back(entry->second);
                indices.erase(entry);
            }
            if (!p_surface.m_fix_end_caps)
            {
                return;
            }
            const auto &state = *p_mesh.m_snapshot;
            const auto &group = *state.m_options.m_constraints;
            std::vector<bool> fixed(state.m_control_mesh.m_vertex_count);
            for (size_t j = 0; j < group.m_fixed_count; ++j)
            {
                fixed[group.m_fixed_control_indices[j]] = true;
            }
            for (size_t i = 0; i < 2; ++i)
            {
                const auto &disk = p_mesh.m_disks.at(i);
                auto inside = [&](const double *p)
                {
                    return std::abs(p[2] - disk[2]) < std::min(p_surface.m_seed_size, p_surface.m_length) * 0.5 &&
                           std::hypot(p[0] - disk[0], p[1] - disk[1]) <= disk[3] + 0.001;
                };
                std::vector<int64_t> ids;
                for (size_t j = 0; j < p_mesh.m_nodes.size(); ++j)
                {
                    if (!inside(p_mesh.m_nodes[j].data()))
                    {
                        continue;
                    }
                    const auto &q = p_mesh.m_reference[j];
                    double best = -2;
                    size_t nearest = 0;
                    for (size_t k = 0; k < fixed.size(); ++k)
                    {
                        const auto *r = state.m_reference_nodes + 3 * k;
                        double dot = q[0] * r[0] + q[1] * r[1] + q[2] * r[2];
                        if (dot > best)
                        {
                            best = dot;
                            nearest = k;
                        }
                    }
                    if (fixed[nearest] && inside(state.m_control_mesh.m_vertices + 3 * nearest))
                    {
                        ids.push_back(p_mesh.m_volume_ids[j]);
                    }
                }
                detail::require(ids.size() >= 3, "Insufficient end cap nodes");
                std::sort(ids.begin(), ids.end());
                p_part.add_node_set(std::move(ids), p_surface.m_name + (i ? "_Head" : "_Bottom"));
            }
        }
    }

    torchfea::PartDefinition BoundaryPart::build_part()
    {
        torchfea::cad::CADBoundary boundary;
        for (size_t i = 0; i < m_meshes.size(); ++i)
        {
            auto &mesh = m_meshes[i];
            torchfea::cad::TriangleMesh shell{
                at::from_blob(mesh.m_nodes.data(), {long(mesh.m_nodes.size()), 3}, at::kDouble),
                at::from_blob(mesh.m_faces.data(), {long(mesh.m_faces.size()), 3}, at::kInt),
                {}};
            const auto set = m_surfaceinterfaces[i]->m_name + "_All";
            if (i == 0)
            {
                boundary.set_exterior(std::move(shell), set);
            }
            else
            {
                boundary.add_cavity(std::move(shell), set);
            }
        }
        static thread_local std::mt19937 rng(std::random_device{}());
        auto part =
            boundary.mesh(m_fea_seed_size * std::uniform_real_distribution<double>(0.9, 1.1)(rng), m_mesh_order);
        for (size_t i = 0; i < m_meshes.size(); ++i)
        {
            bind_nodes(m_meshes[i], dynamic_cast<const CPGEOSurface &>(*m_surfaceinterfaces[i]), part);
        }
        return part;
    }
}
