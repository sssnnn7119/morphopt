#include "shapeopt/surfaces/mesh_surface.h"

#include <vtkCellArray.h>
#include <vtkNew.h>
#include <vtkPolyData.h>
#include <vtkSTLReader.h>

#include <limits>
#include <stdexcept>

namespace morphopt
{
    MeshSurface::MeshSurface(const std::string &p_name, std::vector<Point> p_vertices, std::vector<Face> p_faces)
        : BaseSurface(p_name, false), m_vertices(std::move(p_vertices)), m_faces(std::move(p_faces))
    {
    }

    std::unique_ptr<MeshSurface> MeshSurface::initialize_from_stl_file(const std::string &p_name,
                                                                       const std::filesystem::path &p_path)
    {
        vtkNew<vtkSTLReader> reader;
        reader->SetFileName(p_path.string().c_str());
        reader->MergingOn();
        reader->Update();
        auto *mesh = reader->GetOutput();
        if (reader->GetErrorCode() || !mesh->GetNumberOfPolys())
        {
            throw std::runtime_error("Cannot read STL surface: " + p_path.string());
        }
        if (mesh->GetNumberOfPoints() > std::numeric_limits<int32_t>::max())
        {
            throw std::runtime_error("STL vertex count exceeds the mesh index range");
        }
        std::vector<Point> vertices(mesh->GetNumberOfPoints());
        for (vtkIdType i = 0; i < mesh->GetNumberOfPoints(); ++i)
        {
            mesh->GetPoint(i, vertices[i].data());
        }

        // CADBoundary checks manifold closure before tetrahedralization.
        auto *triangles = mesh->GetPolys();
        std::vector<Face> faces(mesh->GetNumberOfPolys());
        for (vtkIdType i = 0; i < triangles->GetNumberOfCells(); ++i)
        {
            vtkIdType count;
            const vtkIdType *ids;
            triangles->GetCellAtId(i, count, ids);
            if (count != 3)
            {
                throw std::runtime_error("Expected triangular STL facets");
            }
            faces[i] = {static_cast<int32_t>(ids[0]), static_cast<int32_t>(ids[1]), static_cast<int32_t>(ids[2])};
        }
        return std::make_unique<MeshSurface>(p_name, std::move(vertices), std::move(faces));
    }
}
