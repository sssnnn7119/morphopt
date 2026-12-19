#include "shapeopt/boundary_part.h"

#include "shapeopt/surfaces/control_mesh.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/mesh_surface.h"

#include <cad/boundary.h>
#include <random>
#include <map>
#include <set>

namespace morphopt
{
    BoundaryPart::BoundaryPart(std::string p_name, std::string p_exterior, double p_seed, int p_order,
                               std::vector<Instance> p_instances)
        : Part(std::move(p_name), std::move(p_exterior), std::move(p_instances)), m_fea_seed_size(p_seed),
          m_mesh_order(p_order)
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
        if (const auto *cpgeo = dynamic_cast<const CPGEOSurface *>(p_surface.get());
            (cpgeo && cpgeo->m_fix_end_caps) || dynamic_cast<const BspSurface *>(p_surface.get()))
        {
            m_node_sets.insert(prefix + "_Bottom");
            m_node_sets.insert(prefix + "_Head");
        }
        m_surfaceinterfaces.push_back(std::move(p_surface));
    }

    void BoundaryPart::add_symmetry(const CPGEOSymmetryConstraint &p_constraint)
    {
        detail::require(p_constraint.m_surface_index < m_surfaceinterfaces.size(), "Invalid CPGEO symmetry surface");
        auto &surface = dynamic_cast<CPGEOSurface &>(*m_surfaceinterfaces.at(p_constraint.m_surface_index));
        surface.m_generators.push_back(p_constraint.m_transform);
    }

    void BoundaryPart::add_relation(SurfaceRelationConstraint p_relation)
    {
        const auto &source = *m_surfaceinterfaces.at(p_relation.m_source);
        auto &target = *m_surfaceinterfaces.at(p_relation.m_target);
        detail::require(!target.m_is_follower && typeid(source) == typeid(target) &&
                            dynamic_cast<const ControlPointSurface *>(&source),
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
            const auto &leader = *m_surfaceinterfaces[relation.m_source];
            auto &follower = *m_surfaceinterfaces[relation.m_target];
            follower.m_is_updatable = leader.m_is_updatable;
            if (const auto *cpgeo = dynamic_cast<const CPGEOSurface *>(&leader))
            {
                auto &copy = static_cast<CPGEOSurface &>(follower);
                copy.m_fix_end_caps = cpgeo->m_fix_end_caps;
                copy.m_seed_size = cpgeo->m_seed_size;
                for (const auto *suffix : {"_Bottom", "_Head"})
                {
                    if (copy.m_fix_end_caps)
                    {
                        m_node_sets.insert(copy.m_name + suffix);
                    }
                    else
                    {
                        m_node_sets.erase(copy.m_name + suffix);
                    }
                }
            }
        }
    }

    at::Tensor BoundaryPart::obtain_design_sensitivity_vars() const
    {
        std::vector<at::Tensor> controls;
        for (size_t i = 0; i < m_meshes.size(); ++i)
        {
            if (m_surfaceinterfaces[i]->m_is_updatable)
            {
                controls.push_back(m_meshes[i].control_points());
            }
        }
        return controls.empty() ? at::Tensor{} : at::cat(controls);
    }

    void BoundaryPart::modify_assembly(const at::Tensor &p_design, torchfea::AssemblyDefinition &p_model) const
    {
        auto nodes = p_model.get_parts().at(m_name)->m_parameters.m_nodes;
        int64_t offset = 0;
        for (size_t i = 0; i < m_meshes.size(); ++i)
        {
            if (!m_surfaceinterfaces[i]->m_is_updatable)
            {
                continue;
            }
            const auto &mesh = m_meshes[i];
            auto count = mesh.control_count();
            auto points = mesh.map_design_nodes(p_design.narrow(0, offset, count));
            nodes = nodes.index_copy(0, at::tensor(mesh.m_volume_ids, at::kLong), points);
            offset += count;
        }
        detail::require(offset == p_design.size(0), "Control count mismatch for " + m_name);
        p_model.set_part_parameters(m_name, torchfea::PartParameters(nodes));
    }

    void BoundaryPart::reinitialize(const fs::path &p_folder, int p_step)
    {
        fs::create_directories(p_folder);
        for (std::size_t i = 0; i < this->m_surfaceinterfaces.size(); ++i)
        {
            const auto &surface = m_surfaceinterfaces[i];
            const auto stem = "Surface-" + std::to_string(i) + "_iter-";
            if (i < this->m_meshes.size())
            {
                if (surface->m_is_follower)
                {
                    continue;
                }
                auto &mesh = m_meshes[i];
                if (mesh.m_bsp)
                {
                    mesh.sample_bsp();
                }
                else if (!mesh.is_discrete())
                {
                    mesh.reinitialize(dynamic_cast<const CPGEOSurface &>(*surface));
                }
                continue;
            }
            fs::path checkpoint;
            if (p_step > 1 && !surface->m_is_follower)
            {
                checkpoint = p_folder / (stem + std::to_string(p_step - 1) + ".npz");
            }
            if (const auto *mesh = dynamic_cast<const MeshSurface *>(surface.get()))
            {
                m_meshes.emplace_back(*mesh);
            }
            else if (auto bsp = std::dynamic_pointer_cast<BspSurface>(surface))
            {
                m_meshes.emplace_back(std::move(bsp), checkpoint);
            }
            else
            {
                m_meshes.emplace_back(dynamic_cast<const CPGEOSurface &>(*surface), checkpoint);
            }
        }
        for (const auto &relation : m_relations)
        {
            relation.reinitialize(m_meshes);
        }
        if (p_step == 1)
        {
            save(p_folder, 0);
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
        void bind_nodes(ControlMesh &p_mesh, const BaseSurface &p_spec, torchfea::PartDefinition &p_part)
        {
            const auto &rows = p_part.get_node_sets().at(p_spec.m_name + "_All");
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
            if (p_mesh.is_discrete())
            {
                return;
            }
            if (p_mesh.m_bsp)
            {
                const auto n = p_mesh.m_bsp->m_columns;
                const auto &ids = p_mesh.m_volume_ids;
                for (int i = 0; i < 2; ++i)
                {
                    const auto start = i ? ids.end() - 2 - n : ids.begin();
                    std::vector<int64_t> cap(start, start + n);
                    cap.push_back(ids[ids.size() - 2 + i]);
                    p_part.add_node_set(std::move(cap), p_spec.m_name + (i ? "_Head" : "_Bottom"));
                }
                return;
            }
            const auto &p_surface = dynamic_cast<const CPGEOSurface &>(p_spec);
            if (p_mesh.m_disks.empty())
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
            Point axis{};
            for (int k = 0; k < 3; ++k)
            {
                axis[k] = p_mesh.m_disks[1][k] - p_mesh.m_disks[0][k];
            }
            const auto length = std::hypot(axis[0], axis[1], axis[2]);
            for (auto &value : axis)
            {
                value /= length;
            }
            for (size_t i = 0; i < 2; ++i)
            {
                const auto &disk = p_mesh.m_disks.at(i);
                auto inside = [&](const double *p)
                {
                    const double x = p[0] - disk[0], y = p[1] - disk[1], z = p[2] - disk[2];
                    const auto axial = x * axis[0] + y * axis[1] + z * axis[2];
                    return std::abs(axial) < .5 * std::min(p_surface.m_seed_size, length) &&
                           x * x + y * y + z * z - axial * axial <= (disk[3] + .001) * (disk[3] + .001);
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
            bind_nodes(m_meshes[i], *m_surfaceinterfaces[i], part);
        }
        return part;
    }
}
