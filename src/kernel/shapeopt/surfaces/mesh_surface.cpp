#include "shapeopt/surfaces/mesh_surface.h"
#include "shapeopt/mesh_io.h"

#include <utility>

namespace morphopt
{
    MeshSurface::MeshSurface(const std::string &p_name, std::vector<Point> p_vertices, std::vector<Face> p_faces)
        : BaseSurface(p_name, false), m_vertices(std::move(p_vertices)), m_faces(std::move(p_faces))
    {
    }

    std::unique_ptr<MeshSurface> MeshSurface::initialize_from_stl_file(const std::string &p_name,
                                                                       const std::filesystem::path &p_path)
    {
        std::vector<Point> vertices;
        std::vector<Face> faces;
        detail::read_stl(p_path, vertices, faces);
        return std::make_unique<MeshSurface>(p_name, std::move(vertices), std::move(faces));
    }
}
