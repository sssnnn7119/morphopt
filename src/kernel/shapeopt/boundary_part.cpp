#include "shapeopt/boundary_part.h"

#include "shapeopt/surfaces/control_mesh.h"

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
        /// Match each boundary sample exactly once and label the fixed patches.
        ///
        /// @param[in,out] p_mesh Current sampled shell.
        /// @param[in] p_surface Initial surface settings.
        /// @param[in] p_tree Spatial index of volume nodes.
        /// @param[in] p_part Mutable TorchFEA definition.
        void bind_nodes(ControlMesh &p_mesh, const CPGEOSurface &p_surface, const py::object &p_tree,
                        const py::object &p_part)
        {
            auto matches = p_tree.attr("query")(p_mesh.m_nodes).cast<py::tuple>();
            p_mesh.m_volume_ids = matches[1].cast<Array<long>>();
            auto set =
                py::set(p_part.attr("get_node_set")(p_surface.m_name + "_All").attr("tolist")()).cast<std::set<long>>();
            detail::require(matches[0].attr("max")().cast<double>() < 1e-5 &&
                                set.size() == py::len(p_mesh.m_volume_ids),
                            "CAD changed the CPGEO boundary");
            for (py::ssize_t j = 0; j < p_mesh.m_volume_ids.size(); ++j)
            {
                detail::require(set.erase(p_mesh.m_volume_ids.at(j)) == 1, "Invalid CAD node correspondence");
            }
            p_mesh.bind_samples(p_part.attr("parameters").attr("nodes").attr("numpy")());
            if (!p_surface.m_fix_end_caps)
            {
                return;
            }
            Array<double> disks = p_mesh.m_disks;
            auto knots =
                py::module_::import("scipy.spatial").attr("cKDTree")(p_mesh.m_snapshot.attr("reference_nodes"));
            Array<long> nearest = knots.attr("query")(p_mesh.m_reference).cast<py::tuple>()[1].cast<Array<long>>();
            auto fixed =
                py::set(p_mesh.m_snapshot.attr("fixed_control_indices").attr("tolist")()).cast<std::set<long>>();
            Array<double> controls = p_mesh.m_snapshot.attr("control_points").cast<Array<double>>();
            for (int i = 0; i < 2; ++i)
            {
                auto inside = [&](const Array<double> &p_points, long p_index)
                {
                    return std::abs(p_points.at(p_index, 2) - disks.at(i, 2)) <
                               std::min(p_surface.m_seed_size, p_surface.m_length) * 0.5 &&
                           std::hypot(p_points.at(p_index, 0) - disks.at(i, 0),
                                      p_points.at(p_index, 1) - disks.at(i, 1)) <= disks.at(i, 3) + 0.001;
                };
                std::vector<long> ids;
                for (long j = 0; j < nearest.size(); ++j)
                {
                    if (fixed.contains(nearest.at(j)) && inside(controls, nearest.at(j)) && inside(p_mesh.m_nodes, j))
                    {
                        ids.push_back(p_mesh.m_volume_ids.at(j));
                    }
                }
                detail::require(ids.size() >= 3, "Insufficient end cap nodes");
                std::sort(ids.begin(), ids.end());
                p_part.attr("add_node_set")(ids, p_surface.m_name + (i ? "_Head" : "_Bottom"));
            }
        }
    }

    py::object BoundaryPart::build_part(const fs::path &p_cache)
    {
        const auto torchfea = py::module_::import("torchfea");
        const auto cad = py::module_::import("torchfea_cad");

        fs::create_directories(p_cache);
        std::vector<std::string> paths;
        for (const auto &mesh : this->m_meshes)
        {
            paths.push_back((p_cache / ("__surface-" + std::to_string(paths.size()) + ".stl")).string());
            py::module_::import("pyvista")
                .attr("PolyData")
                .attr("from_regular_faces")(mesh.m_nodes, mesh.m_faces)
                .attr("save")(paths.back(), py::arg("binary") = true);
        }

        // CADHistory owns the Gmsh session. Each closed STL contributes one shell.
        std::map<int, std::size_t> tags;
        py::dict operation;
        operation["id"] = "boundary";
        operation["input_ids"] = py::tuple();
        operation["kind"] = "morphopt_geometry";
        operation["apply_occ"] = py::cpp_function(
            [paths, &tags](py::object)
            {
                auto gmsh = py::module_::import("gmsh");
                auto model = gmsh.attr("model"), geo = model.attr("geo");
                std::vector<int> loops;
                for (const auto &path : paths)
                {
                    auto before = py::set(model.attr("getEntities")(2));
                    gmsh.attr("merge")(path);
                    auto added = py::set(model.attr("getEntities")(2)).attr("difference")(before);
                    detail::require(py::len(added) == 1, "Expected one closed shell per CPGEO surface");
                    int tag = added.attr("pop")().cast<py::tuple>()[1].cast<int>();
                    tags.emplace(tag, loops.size());
                    loops.push_back(geo.attr("addSurfaceLoop")(std::vector<int>{tag}).cast<int>());
                }
                auto volume = geo.attr("addVolume")(loops);
                geo.attr("synchronize")();
                auto volumes = py::make_tuple(py::make_tuple(3, volume));
                auto boundary =
                    model.attr("getBoundary")(volumes, py::arg("oriented") = false, py::arg("recursive") = false);
                detail::require(py::len(boundary) == tags.size(), "Boundary topology changed during assembly");
                for (auto item : boundary)
                {
                    detail::require(tags.contains(item.cast<py::tuple>()[1].cast<int>()), "Unexpected CAD surface");
                }
                return volumes;
            });
        auto type = py::module_::import("builtins").attr("type")("Boundary", py::tuple(), operation);
        // Register a native operation through the CADOperation abstract base class.
        cad.attr("CADOperation").attr("register")(type);
        auto history = cad.attr("CADHistory")();
        history.attr("add")(type());
        const double size = m_fea_seed_size * py::module_::import("random").attr("uniform")(0.9, 1.1).cast<double>();
        auto data = history.attr("mesh_data")(size);
        auto part = torchfea.attr("PartDefinition")(torchfea.attr("PartParameters")(data.attr("nodes")));
        auto elements = torchfea.attr("C3D4Definition")(data.attr("connectivity"));
        part.attr("add_element")(elements, "C3D4");
        py::dict sets = data.attr("set_nodes"), surfaces = data.attr("surfaces");
        for (auto [key, rows] : sets)
        {
            auto label = key.cast<std::string>();
            if (!label.starts_with("gmsh_nodes_"))
            {
                part.attr("add_node_set")(rows, key);
            }
        }

        for (auto [key, groups] : surfaces)
        {
            auto label = key.cast<std::string>();
            py::list faces;
            for (auto group : groups)
            {
                auto pair = group.cast<py::tuple>();
                if (py::len(pair[0]))
                {
                    faces.append(py::make_tuple("C3D4", pair[0], pair[1]));
                }
            }
            auto face = torchfea.attr("SurfaceDefinition")(faces);
            if (label.starts_with("gmsh_surface_"))
            {
                const auto index = tags.at(std::stoi(label.substr(13)));
                const auto rows = sets[py::str("gmsh_nodes_" + label.substr(13))];
                const auto set = m_surfaceinterfaces.at(index)->m_name + "_All";
                label = "face_" + std::to_string(index);
                part.attr("add_node_set")(rows, label + "_nodes");
                auto unique = py::module_::import("numpy").attr("unique");
                part.attr("add_node_set")(unique(rows), set);
                py::list ordered;
                for (auto group : faces)
                {
                    auto side = group.cast<py::tuple>();
                    ordered.append(py::make_tuple("C3D4", unique(side[1]), side[2]));
                }
                part.attr("add_surface")(torchfea.attr("SurfaceDefinition")(ordered), set);
            }
            part.attr("add_surface")(face, label);
        }
        part.attr("exterior_surface") = m_exterior_surface;
        auto nodes = part.attr("parameters").attr("nodes").attr("numpy")();
        auto tree = py::module_::import("scipy.spatial").attr("cKDTree")(nodes);
        for (std::size_t i = 0; i < this->m_meshes.size(); ++i)
        {
            bind_nodes(this->m_meshes[i], dynamic_cast<const CPGEOSurface &>(*this->m_surfaceinterfaces[i]), tree,
                       part);
        }
        return part;
    }
}
