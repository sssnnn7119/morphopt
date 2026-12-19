#include "postprocess/snapshots.h"

#include "optcore/history.h"
#include "optcore/objfunc.h"
#include "shapeopt/boundary_part.h"

#include <iomanip>
#include <sstream>

namespace morphopt
{
    namespace
    {
        /// Build a triangular PyVista block with VTK cell lengths.
        ///
        /// @param[in] p_points Cartesian vertices.
        /// @param[in] p_faces Triangle indices.
        /// @return Independently owned visualization surface.
        py::object polydata(const py::object &p_points, const Array<int> &p_faces)
        {
            Array<long> cells({p_faces.shape(0), 4L});
            for (long i = 0; i < p_faces.shape(0); ++i)
            {
                cells.mutable_at(i, 0) = 3;
                for (int j = 0; j < 3; ++j)
                {
                    cells.mutable_at(i, j + 1) = p_faces.at(i, j);
                }
            }
            return py::module_::import("pyvista").attr("PolyData")(p_points, cells, py::arg("deep") = true);
        }

    }

    void save_snapshot(const Params &p_params, const ObjectiveFunction &p_objective, const fs::path &p_log, int p_step)
    {
        const auto pv = py::module_::import("pyvista");
        auto scene = pv.attr("MultiBlock")();
        auto surfaces = pv.attr("MultiBlock")();
        auto displacements = pv.attr("MultiBlock")();
        const auto &part = dynamic_cast<const BoundaryPart &>(*p_params.m_geometry.interfaces().front());
        auto plotter =
            pv.attr("Plotter")(py::arg("off_screen") = true, py::arg("window_size") = py::make_tuple(1200, 1200));
        plotter.attr("set_background")("white");
        for (std::size_t i = 0; i < part.m_meshes.size(); ++i)
        {
            const auto &mesh = part.m_meshes[i];
            auto faces = mesh.m_snapshot.attr("triangles").cast<Array<int>>();
            auto surface = polydata(mesh.m_evaluated, faces);
            surface.attr("compute_normals")(py::arg("inplace") = true);
            surfaces[py::str("surface_" + std::to_string(i))] = surface;
            auto updated =
                polydata(mesh.m_model.attr("evaluate_reference")(mesh.m_snapshot.attr("reference_nodes")), faces);
            plotter.attr("add_mesh")(updated, py::arg("color") = i ? "#e59c47" : "#71899a",
                                     py::arg("opacity") = i ? 1. : 0.4, py::arg("smooth_shading") = true);
        }
        for (std::size_t i = 0; i < part.m_meshes.size(); ++i)
        {
            const auto &state = part.m_meshes[i].m_snapshot;
            auto net = polydata(state.attr("control_points"), state.attr("triangles").cast<Array<int>>());
            surfaces[py::str("net_" + std::to_string(i))] = net.attr("extract_all_edges")();
        }
        plotter.attr("enable_parallel_projection")();
        plotter.attr("view_vector")(py::make_tuple(-0.813798, -0.469846, 0.34202));
        plotter.attr("screenshot")((p_log / "params" / (std::to_string(p_step) + ".jpg")).string());
        plotter.attr("close")();
        auto part_block = pv.attr("MultiBlock")();
        part_block["BoundaryPart"] = surfaces;
        auto group = pv.attr("MultiBlock")();
        group[py::str(part.m_name)] = part_block;
        scene["Part"] = group;
        py::object assembly = p_objective.m_fe.attr("assembly");
        auto torch = py::module_::import("torch");
        auto index = Json::object();
        const auto &exterior = part.m_meshes.front();
        auto ids = torch.attr("as_tensor")(exterior.m_volume_ids);
        for (const auto &instance : part.instances())
        {
            auto nodes = assembly.attr("get_instance")(instance.m_name).attr("nodes").attr("index_select")(0, ids);
            auto mesh = polydata(nodes.attr("detach")().attr("cpu")().attr("numpy")(), exterior.m_faces);
            for (const auto &name : p_params.m_feamodel.m_steps)
            {
                py::object result = p_objective.m_fe_results[py::str(name)];
                assembly.attr("apply")(py::none(), result.attr("work_condition"));
                auto [begin, end] = assembly.attr("get_rgc_slice")(instance.m_name).cast<std::pair<long, long>>();
                auto rgc = assembly.attr("gc_to_rgc")(result.attr("gc").attr("cpu")());
                auto displacement =
                    rgc.attr("narrow")(0, begin, end - begin).attr("reshape")(-1, 3).attr("index_select")(0, ids);
                mesh.attr("point_data")[py::str("U_" + name)] = displacement.attr("detach")().attr("numpy")();
                index[name].push_back(instance.m_name);
            }
            displacements[py::str(instance.m_name)] = mesh;
        }
        scene["Displacement"] = displacements;
        std::ostringstream stem;
        stem << "iteration_" << std::setfill('0') << std::setw(6) << p_step;
        const auto folder = p_log / "views" / stem.str();
        auto writer = py::module_::import("vtkmodules.vtkIOXML").attr("vtkXMLMultiBlockDataWriter")();
        writer.attr("SetFileName")(folder.string() + ".vtm");
        writer.attr("SetInputData")(scene);
        writer.attr("SetDataModeToAppended")();
        writer.attr("EncodeAppendedDataOff")();
        writer.attr("SetCompressorTypeToLZMA")();
        writer.attr("SetCompressionLevel")(1);
        writer.attr("SetBlockSize")(262144);
        detail::require(writer.attr("Write")().cast<int>() && !writer.attr("GetErrorCode")().cast<int>(),
                        "Cannot save VTK scene");
        detail::publish(folder / "load_cases.json", index.dump());
    }
}
