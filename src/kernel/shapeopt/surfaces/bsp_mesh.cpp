#include "shapeopt/surfaces/bsp_surface.h"
#include "shapeopt/surfaces/grouped_basis.h"
#include "shapeopt/surfaces/npz.h"

#include <cstring>

namespace morphopt
{
    ControlMesh::ControlMesh(std::shared_ptr<BspSurface> p_surface, const fs::path &p_checkpoint)
        : m_bsp(std::move(p_surface))
    {
        auto &surface = *m_bsp;
        surface.m_initial_controls = surface.project(surface.m_controls);
        if (!p_checkpoint.empty())
        {
            auto state = load_npz(p_checkpoint);
            const auto &controls = state.at("control_points");
            detail::require(controls.sizes() == surface.m_controls.sizes() &&
                                state.at("degree").item<int>() == surface.m_degree &&
                                state.at("size").equal(at::tensor({surface.m_rows, surface.m_columns}, at::kLong)),
                            "Mismatched BSP control net");
            surface.m_controls = controls.to(at::kDouble);
        }
        else
        {
            surface.m_controls = surface.m_initial_controls;
        }
        const int rows = surface.m_rows, columns = surface.m_columns;
        std::tie(m_indices, m_weights) = surface.basis(rows, columns);
        // Clockwise rings close without a duplicate seam. The cap centers stay on the end planes.
        for (int j = 0; j < columns; ++j)
        {
            const int next = (j + 1) % columns;
            for (int i = 0; i < rows - 1; ++i)
            {
                const int a = i * columns + j, b = i * columns + next;
                m_faces.push_back({a, a + columns, b + columns});
                m_faces.push_back({a, b + columns, b});
            }
            const int top = (rows - 1) * columns;
            m_faces.push_back({rows * columns, j, next});
            m_faces.push_back({rows * columns + 1, top + next, top + j});
        }
        sample_bsp();
    }

    Tensor ControlMesh::bsp_points(const Tensor &p_controls) const
    {
        const auto n = m_bsp->m_columns;
        const auto side = GroupedBasis(m_indices, m_weights.narrow(0, 0, 1))(p_controls).squeeze(1);
        return at::cat({side, side.narrow(0, 0, n).mean(0, true), side.narrow(0, side.size(0) - n, n).mean(0, true)});
    }

    void ControlMesh::sample_bsp()
    {
        const auto nodes = bsp_points(m_bsp->m_controls).contiguous();
        m_nodes.resize(nodes.size(0));
        std::memcpy(m_nodes.data(), nodes.data_ptr<double>(), nodes.nbytes());
    }

    Tensor ControlMesh::node_normals(const Tensor &p_controls) const
    {
        if (is_discrete())
        {
            return vertex_geometry().second.to(p_controls.device());
        }
        const auto field =
            m_bsp ? GroupedBasis(m_indices, m_weights.narrow(0, 0, 3))(p_controls)
                  : GroupedBasis(*basis(m_reference, CPGEO_BASIS_FIRST), false, p_controls.device())(p_controls);
        auto normals = at::cross(field.select(1, 1), field.select(1, 0), 1);
        normals = normals / normals.norm(2, 1, true);
        if (!m_bsp)
        {
            return normals;
        }
        // Rigid followers may tilt the cylinder. Both cap normals follow its original axis.
        const auto &initial = m_bsp->m_initial_controls;
        const auto width = m_bsp->m_columns;
        auto axis = initial.narrow(0, initial.size(0) - width, width).mean(0) - initial.narrow(0, 0, width).mean(0);
        axis = (axis / axis.norm()).to(normals.options());
        return at::cat({normals, at::stack({axis, -axis})});
    }
}
