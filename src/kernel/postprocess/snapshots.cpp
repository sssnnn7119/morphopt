#include "postprocess/snapshots.h"

#include "optcore/history.h"
#include "optcore/objfunc.h"
#include "shapeopt/boundary_part.h"
#include "shapeopt/surfaces/bsp_surface.h"
#include "simp/simpmaterial.h"

#include <vtkDataSetSurfaceFilter.h>
#include <vtkImageData.h>
#include <vtkFieldData.h>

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

        /// Sample the relative stiffness in VTK point order.
        ///
        /// @param[in] p_material Current design field.
        /// @return Uniform grid with physical density and full-density scale.
        vtkSmartPointer<vtkImageData> density_grid(const SIMP_BSPFieldMaterials &p_material)
        {
            auto grid = vtkSmartPointer<vtkImageData>::New();
            const auto &bounds = p_material.m_bounding_box;
            int size[3];
            double spacing[3];
            for (int i = 0; i < 3; ++i)
            {
                size[i] = 2 * p_material.m_bsp_size[i] - 1;
                spacing[i] = (bounds[2 * i + 1] - bounds[2 * i]) / (size[i] - 1);
            }
            grid->SetDimensions(size);
            grid->SetOrigin(bounds[0], bounds[2], bounds[4]);
            grid->SetSpacing(spacing);
            grid->AllocateScalars(VTK_DOUBLE, 1);
            grid->GetPointData()->GetScalars()->SetName("density");
            const auto values = p_material.density_grid().cpu().contiguous();
            detail::require(values.numel() == grid->GetNumberOfPoints(), "Invalid density grid");
            std::copy_n(values.data_ptr<double>(), values.numel(), static_cast<double *>(grid->GetScalarPointer()));
            vtkNew<vtkDoubleArray> maximum;
            maximum->SetName("density_max");
            maximum->InsertNextValue(p_material.mumax());
            grid->GetFieldData()->AddArray(maximum);
            return grid;
        }

        /// Preserve the solver's boundary node identifiers, including midside nodes.
        ///
        /// @param[in] p_instance Solved instance with expanded surface connectivity.
        /// @return Compact exterior and corresponding node indices.
        std::pair<vtkSmartPointer<vtkPolyData>, at::Tensor> exterior_mesh(const torchfea::Instance &p_instance)
        {
            const auto &surface = p_instance.get_part().get_surface(torchfea::Part::m_exterior_name);
            auto triangles = surface.get_triangle_mesh().cpu().contiguous();
            auto nodes = p_instance.get_nodes().cpu();
            std::vector<int32_t> compact(nodes.size(0), -1);
            std::vector<int64_t> indices;
            std::vector<int32_t> faces;
            faces.reserve(triangles.numel());
            const auto *data = triangles.data_ptr<int64_t>();
            for (int64_t i = 0; i < triangles.numel(); ++i)
            {
                auto &index = compact.at(data[i]);
                if (index < 0)
                {
                    index = indices.size();
                    indices.push_back(data[i]);
                }
                faces.push_back(index);
            }
            auto ids = at::tensor(indices, at::kLong);
            auto points = nodes.index_select(0, ids).contiguous();
            return {polydata(points.data_ptr<double>(), points.size(0), faces.data(), triangles.size(0)), ids};
        }

        /// Export the current or accepted surface in the same connectivity as its control model.
        ///
        /// @param[in] p_mesh Frozen evaluation with a live set of controls.
        /// @param[in] p_updated Use the accepted design for the preview.
        /// @return Triangular surface for VTK.
        vtkSmartPointer<vtkPolyData> surface_mesh(const ControlMesh &p_mesh, bool p_updated)
        {
            if (p_mesh.is_discrete())
            {
                return polydata(p_mesh.m_nodes.front().data(), p_mesh.m_nodes.size(), p_mesh.m_faces.front().data(),
                                p_mesh.m_faces.size());
            }
            if (p_mesh.m_bsp)
            {
                auto nodes = p_mesh.bsp_points(p_mesh.m_bsp->m_controls).contiguous();
                return polydata(nodes.data_ptr<double>(), nodes.size(0), p_mesh.m_faces.front().data(),
                                p_mesh.m_faces.size());
            }
            const auto &net = p_mesh.m_snapshot->m_control_mesh;
            if (!p_updated)
            {
                return polydata(p_mesh.m_evaluated.front().data(), p_mesh.m_evaluated.size(), net.m_triangles,
                                net.m_triangle_count);
            }
            auto updated = p_mesh.evaluate(p_mesh.m_snapshot->m_reference_nodes, net.m_vertex_count);
            return polydata(updated.front().data(), updated.size(), net.m_triangles, net.m_triangle_count);
        }

        /// Add the sampled design and control nets from one solved boundary.
        ///
        /// @param[in] part Boundary part at equilibrium.
        /// @param[in,out] surfaces Destination multiblock.
        void save_surfaces(const BoundaryPart &part, vtkMultiBlockDataSet *surfaces)
        {
            for (size_t i = 0; i < part.m_meshes.size(); ++i)
            {
                const auto &mesh = part.m_meshes[i];
                vtkNew<vtkPolyDataNormals> normals;
                normals->SetInputData(surface_mesh(mesh, false));
                normals->SplittingOff();
                normals->Update();
                append(surfaces, "surface_" + std::to_string(i), normals->GetOutput());
            }
            for (size_t i = 0; i < part.m_meshes.size(); ++i)
            {
                if (part.m_meshes[i].is_discrete())
                {
                    continue;
                }
                if (const auto &bsp = part.m_meshes[i].m_bsp)
                {
                    auto net = polydata(bsp->m_controls.data_ptr<double>(), bsp->m_controls.size(0), nullptr, 0);
                    vtkNew<vtkCellArray> lines;
                    for (int row = 0; row < bsp->m_rows; ++row)
                    {
                        for (int col = 0; col < bsp->m_columns; ++col)
                        {
                            const int a = row * bsp->m_columns + col;
                            vtkIdType pair[] = {a, row * bsp->m_columns + (col + 1) % bsp->m_columns};
                            lines->InsertNextCell(2, pair);
                            if (row + 1 < bsp->m_rows)
                            {
                                pair[1] = a + bsp->m_columns;
                                lines->InsertNextCell(2, pair);
                            }
                        }
                    }
                    net->SetLines(lines);
                    append(surfaces, "net_" + std::to_string(i), net);
                    continue;
                }
                const auto &net = part.m_meshes[i].m_snapshot->m_control_mesh;
                vtkNew<vtkExtractEdges> edges;
                edges->SetInputData(
                    polydata(net.m_vertices, net.m_vertex_count, net.m_triangles, net.m_triangle_count));
                edges->UseAllPointsOn();
                edges->Update();
                append(surfaces, "net_" + std::to_string(i), edges->GetOutput());
            }
        }
    }

    void save_preview(const Params &p_params, const fs::path &p_path)
    {
        vtkNew<vtkRenderer> renderer;
        renderer->SetBackground(1, 1, 1);
        for (const auto &component : p_params.m_geometry.interfaces())
        {
            const auto *part = dynamic_cast<const BoundaryPart *>(component.get());
            if (!part)
            {
                continue;
            }
            for (size_t i = 0; i < part->m_meshes.size(); ++i)
            {
                const auto &mesh = part->m_meshes[i];
                vtkNew<vtkPolyDataNormals> normals;
                normals->SetInputData(surface_mesh(mesh, true));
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
        }
        bool density_view = false;
        for (const auto &component : p_params.m_materials.interfaces())
        {
            if (const auto *material = dynamic_cast<const SIMP_BSPFieldMaterials *>(component.get()))
            {
                density_view = true;
                vtkNew<vtkDataSetSurfaceFilter> surface;
                surface->SetInputData(density_grid(*material));
                vtkNew<vtkPolyDataMapper> mapper;
                mapper->SetInputConnection(surface->GetOutputPort());
                mapper->SetScalarRange(0., material->mumax());
                vtkNew<vtkActor> actor;
                actor->SetMapper(mapper);
                renderer->AddActor(actor);
            }
        }
        vtkNew<vtkRenderWindow> window;
        window->SetOffScreenRendering(1);
        window->AddRenderer(renderer);
        window->SetSize(1200, 1200);
        auto *camera = renderer->GetActiveCamera();
        camera->ParallelProjectionOn();
        if (density_view)
        {
            camera->SetPosition(0, 0, 1);
            camera->SetViewUp(0, 1, 0);
        }
        else
        {
            camera->SetPosition(-0.813798, -0.469846, 0.34202);
            camera->SetViewUp(0, 0, 1);
        }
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

    void save_snapshot(const Params &p_params, const ObjectiveFunction &p_objective, const fs::path &p_log, int p_step)
    {
        vtkNew<vtkMultiBlockDataSet> scene, parts, materials, displacements;
        auto &assembly = p_objective.m_fe->get_assembly();
        auto index = Json::object();
        for (const auto &component : p_params.m_geometry.interfaces())
        {
            if (const auto *part = dynamic_cast<const BoundaryPart *>(component.get()))
            {
                vtkNew<vtkMultiBlockDataSet> block, surfaces;
                append(parts, part->m_name, block);
                append(block, "BoundaryPart", surfaces);
                save_surfaces(*part, surfaces);
            }
            for (const auto &instance : component->instances())
            {
                auto [mesh, ids] = exterior_mesh(assembly.get_instance(instance.m_name));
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
                    field->SetNumberOfTuples(ids.numel());
                    std::copy_n(displacement.data_ptr<double>(), displacement.numel(), field->GetPointer(0));
                    mesh->GetPointData()->AddArray(field);
                    index[name].push_back(instance.m_name);
                }
                append(displacements, instance.m_name, mesh);
            }
        }
        for (const auto &component : p_params.m_materials.interfaces())
        {
            if (const auto *material = dynamic_cast<const SIMP_BSPFieldMaterials *>(component.get()))
            {
                vtkNew<vtkMultiBlockDataSet> block, fields;
                append(materials, material->m_name, block);
                append(block, "SIMP_BSPFieldMaterials", fields);
                append(fields, "mesh_0", density_grid(*material));
            }
        }
        if (parts->GetNumberOfBlocks())
        {
            append(scene, "Part", parts);
        }
        if (materials->GetNumberOfBlocks())
        {
            append(scene, "Material", materials);
        }
        append(scene, "Displacement", displacements);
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
