#include "postprocess/snapshots.h"

#include "optcore/history.h"
#include "optcore/objfunc.h"
#include "shapeopt/boundary_part.h"

#include <vtkActor.h>
#include <vtkAutoInit.h>
#include <vtkCamera.h>
#include <vtkCellArray.h>
#include <vtkDoubleArray.h>
#include <vtkExtractEdges.h>
#include <vtkInformation.h>
#include <vtkJPEGWriter.h>
#include <vtkMultiBlockDataSet.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkPolyDataMapper.h>
#include <vtkPolyDataNormals.h>
#include <vtkProperty.h>
#include <vtkRenderWindow.h>
#include <vtkRenderer.h>
#include <vtkWindowToImageFilter.h>
#include <vtkXMLMultiBlockDataWriter.h>

VTK_MODULE_INIT(vtkRenderingOpenGL2);

namespace morphopt
{
    namespace
    {
        /// Append a named child to the result tree.
        /// @param[in,out] p_parent Container block.
        /// @param[in] p_name Display label.
        /// @param[in] p_child Mesh or nested group.
        void append(vtkMultiBlockDataSet *p_parent, const std::string &p_name, vtkDataObject *p_child)
        {
            auto i = p_parent->GetNumberOfBlocks();
            p_parent->SetBlock(i, p_child);
            p_parent->GetMetaData(i)->Set(vtkCompositeDataSet::NAME(), p_name.c_str());
        }

        /// Copy a packed triangular surface into a VTK block.
        /// @param[in] p_points Packed xyz coordinates.
        /// @param[in] p_count Number of points.
        /// @param[in] p_faces Packed connectivity.
        /// @param[in] p_size Number of triangles.
        /// @return Surface with the original point numbering.
        vtkSmartPointer<vtkPolyData> polydata(const double *p_points, size_t p_count, const int32_t *p_faces,
                                              size_t p_size)
        {
            vtkNew<vtkPoints> points;
            points->SetDataTypeToDouble();
            points->SetNumberOfPoints(p_count);
            for (size_t i = 0; i < p_count; ++i)
            {
                points->SetPoint(i, p_points + 3 * i);
            }
            vtkNew<vtkCellArray> cells;
            for (size_t i = 0; i < p_size; ++i)
            {
                vtkIdType face[] = {p_faces[3 * i], p_faces[3 * i + 1], p_faces[3 * i + 2]};
                cells->InsertNextCell(3, face);
            }
            auto block = vtkSmartPointer<vtkPolyData>::New();
            block->SetPoints(points);
            block->SetPolys(cells);
            return block;
        }

        /// Render the accepted design in the standard parallel view.
        /// @param[in] p_part Updated control meshes.
        /// @param[in] p_path Preview JPEG.
        void preview(const BoundaryPart &p_part, const fs::path &p_path)
        {
            vtkNew<vtkRenderer> renderer;
            renderer->SetBackground(1, 1, 1);
            for (size_t i = 0; i < p_part.m_meshes.size(); ++i)
            {
                const auto &mesh = p_part.m_meshes[i];
                const auto &net = mesh.m_snapshot->m_control_mesh;
                auto updated = mesh.evaluate(mesh.m_snapshot->m_reference_nodes, net.m_vertex_count);
                vtkNew<vtkPolyDataNormals> normals;
                normals->SetInputData(
                    polydata(updated.front().data(), updated.size(), net.m_triangles, net.m_triangle_count));
                normals->SplittingOff();
                vtkNew<vtkPolyDataMapper> mapper;
                mapper->SetInputConnection(normals->GetOutputPort());
                vtkNew<vtkActor> actor;
                actor->SetMapper(mapper);
                actor->GetProperty()->SetColor(i ? 229. / 255 : 113. / 255, i ? 156. / 255 : 137. / 255,
                                               i ? 71. / 255 : 154. / 255);
                actor->GetProperty()->SetOpacity(i ? 1. : 0.4);
                renderer->AddActor(actor);
            }
            vtkNew<vtkRenderWindow> window;
            window->SetOffScreenRendering(1);
            window->AddRenderer(renderer);
            window->SetSize(1200, 1200);
            auto *camera = renderer->GetActiveCamera();
            camera->ParallelProjectionOn();
            camera->SetPosition(-0.813798, -0.469846, 0.34202);
            camera->SetViewUp(0, 0, 1);
            renderer->ResetCamera();
            window->Render();
            vtkNew<vtkWindowToImageFilter> image;
            image->SetInput(window);
            image->ReadFrontBufferOff();
            vtkNew<vtkJPEGWriter> writer;
            writer->SetFileName(p_path.c_str());
            writer->SetInputConnection(image->GetOutputPort());
            writer->Write();
            detail::require(!writer->GetErrorCode() && fs::exists(p_path), "Cannot save preview");
        }
    }

    void save_snapshot(const Params &p_params, const ObjectiveFunction &p_objective, const fs::path &p_log, int p_step)
    {
        const auto &part = dynamic_cast<const BoundaryPart &>(*p_params.m_geometry.interfaces().front());
        preview(part, p_log / "params" / (std::to_string(p_step) + ".jpg"));
        vtkNew<vtkMultiBlockDataSet> scene, group, part_block, surfaces, displacements;
        append(scene, "Part", group);
        append(group, part.m_name, part_block);
        append(part_block, "BoundaryPart", surfaces);
        append(scene, "Displacement", displacements);
        for (size_t i = 0; i < part.m_meshes.size(); ++i)
        {
            const auto &mesh = part.m_meshes[i];
            const auto &net = mesh.m_snapshot->m_control_mesh;
            vtkNew<vtkPolyDataNormals> normals;
            normals->SetInputData(polydata(mesh.m_evaluated.front().data(), mesh.m_evaluated.size(), net.m_triangles,
                                           net.m_triangle_count));
            normals->SplittingOff();
            normals->Update();
            append(surfaces, "surface_" + std::to_string(i), normals->GetOutput());
        }
        for (size_t i = 0; i < part.m_meshes.size(); ++i)
        {
            const auto &net = part.m_meshes[i].m_snapshot->m_control_mesh;
            vtkNew<vtkExtractEdges> edges;
            edges->SetInputData(polydata(net.m_vertices, net.m_vertex_count, net.m_triangles, net.m_triangle_count));
            edges->UseAllPointsOn();
            edges->Update();
            append(surfaces, "net_" + std::to_string(i), edges->GetOutput());
        }
        auto &assembly = p_objective.m_fe->get_assembly();
        auto index = Json::object();
        const auto &exterior = part.m_meshes.front();
        auto ids = at::tensor(exterior.m_volume_ids, at::kLong);
        for (const auto &instance : part.instances())
        {
            auto nodes = assembly.get_instance(instance.m_name).get_nodes().cpu().index_select(0, ids).contiguous();
            auto mesh = polydata(nodes.data_ptr<double>(), nodes.size(0), exterior.m_faces.front().data(),
                                 exterior.m_faces.size());
            for (const auto &name : p_params.m_feamodel.m_steps)
            {
                const auto &result = p_objective.m_fe->get_solver().get_result(name);
                assembly.apply(nullptr, result.m_work_condition, 1.);
                auto [begin, end] = assembly.get_rgc_slice(instance.m_name);
                auto displacement = assembly.gc_to_rgc(result.m_gc.cpu())
                                        .narrow(0, begin, end - begin)
                                        .reshape({-1, 3})
                                        .index_select(0, ids)
                                        .contiguous();
                vtkNew<vtkDoubleArray> field;
                field->SetName(("U_" + name).c_str());
                field->SetNumberOfComponents(3);
                field->SetNumberOfTuples(nodes.size(0));
                std::copy_n(displacement.data_ptr<double>(), displacement.numel(), field->GetPointer(0));
                mesh->GetPointData()->AddArray(field);
                index[name].push_back(instance.m_name);
            }
            append(displacements, instance.m_name, mesh);
        }
        const auto folder = p_log / "views" / std::format("iteration_{:06}", p_step);
        vtkNew<vtkXMLMultiBlockDataWriter> writer;
        writer->SetFileName((folder.string() + ".vtm").c_str());
        writer->SetInputData(scene);
        writer->SetDataModeToAppended();
        writer->EncodeAppendedDataOff();
        writer->SetCompressorTypeToLZMA();
        writer->SetCompressionLevel(1);
        writer->SetBlockSize(262144);
        detail::require(writer->Write() && !writer->GetErrorCode(), "Cannot save VTK scene");
        detail::publish(folder / "load_cases.json", index.dump());
    }
}
