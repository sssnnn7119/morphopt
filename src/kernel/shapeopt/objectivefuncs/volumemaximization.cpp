#include "shapeopt/objectivefuncs/volumemaximization.h"

#include "shapeopt/surfaces/shape_samples.h"

namespace morphopt
{
    Tensor VolumeMaximization::operator()(const GeometryValues &p_values, double, bool, bool)
    {
        const auto &points = p_values.m_positions.at(m_surf_idx);
        const auto &faces = p_values.m_blocks.at(m_surf_idx).m_faces;
        const auto corners = points.index_select(0, faces.flatten()).view({-1, 3, 3});
        const auto cross = at::cross(corners.select(1, 0), corners.select(1, 1), 1);
        return -(cross * corners.select(1, 2)).sum() * (m_weight / 6.);
    }
}
