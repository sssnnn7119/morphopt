#include "shapeopt/surfaces/mesh_surface.h"
#include "shapeopt/mesh_io.h"

#include <ATen/ATen.h>

#include <utility>

namespace morphopt
{
    MeshSurface::MeshSurface(const std::string &p_name, std::vector<Point> p_vertices, std::vector<Face> p_faces)
        : BaseSurface(p_name, false)
    {
        this->m_nodes = std::move(p_vertices);
        this->m_faces = std::move(p_faces);
    }

    std::unique_ptr<MeshSurface> MeshSurface::initialize_from_stl_file(const std::string &p_name,
                                                                       const std::filesystem::path &p_path)
    {
        auto [vertices, faces] = detail::read_stl(p_path);
        return std::make_unique<MeshSurface>(p_name, std::move(vertices), std::move(faces));
    }

    at::Tensor MeshSurface::control_points() const
    {
        return at::from_blob(const_cast<Point *>(this->m_nodes.data()), {this->control_count(), 3}, at::kDouble)
            .clone();
    }

    at::Tensor MeshSurface::node_normals(const at::Tensor &p_controls) const
    {
        auto [areas, normals] = this->vertex_geometry();
        return normals.to(p_controls.device());
    }

    std::tuple<at::Tensor, at::Tensor> MeshSurface::vertex_geometry() const
    {
        const auto nodes = this->control_points();
        const auto faces =
            at::from_blob(const_cast<Face *>(this->m_faces.data()), {int64_t(this->m_faces.size()), 3}, at::kInt)
                .to(at::kLong);
        const auto corners = nodes.index_select(0, faces.flatten()).view({-1, 3, 3}).unbind(1);
        const auto vectors = at::cross(corners[2] - corners[0], corners[1] - corners[0], 1);
        const auto weights = vectors.norm(2, 1) / 6.;
        auto areas = at::zeros({nodes.size(0)}, nodes.options());
        auto normals = at::zeros_like(nodes);
        for (const auto &ids : faces.unbind(1))
        {
            areas.index_add_(0, ids, weights);
            normals.index_add_(0, ids, vectors);
        }
        return {areas, normals / normals.norm(2, 1, true).clamp_min(1e-15)};
    }
}
