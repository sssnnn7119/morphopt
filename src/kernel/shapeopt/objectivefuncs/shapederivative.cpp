#include "shapeopt/objectivefuncs/shapederivative.h"

#include "shapeopt/surfaces/grouped_basis.h"

namespace morphopt
{
    Tensor ShapeDerivative::operator()(const GeometryValues &p_values) const
    {
        auto physical = at::zeros({}, p_values.m_controls.front().options());
        for (std::size_t i = 0; i < p_values.m_controls.size(); ++i)
        {
            const auto &block = p_values.m_blocks[i];
            if (block.m_active)
            {
                physical = physical + ((p_values.m_controls[i] - block.m_origin) * block.m_gradient).sum();
            }
        }
        return physical;
    }

    void QuadraticShapeDerivative::initialize(const std::vector<ShapeSamples> &p_blocks)
    {
        std::vector<Tensor> points, gradients;
        std::vector<int64_t> layout;
        for (const auto &block : p_blocks)
        {
            layout.push_back(block.m_origin.numel());
            layout.push_back(block.m_active);
            if (block.m_active)
            {
                points.push_back(block.m_origin.flatten());
                gradients.push_back(block.m_gradient.flatten());
            }
        }
        m_history.observe(at::cat(points), at::cat(gradients), std::move(layout));
    }

    Tensor QuadraticShapeDerivative::operator()(const GeometryValues &p_values) const
    {
        std::vector<Tensor> points;
        for (std::size_t i = 0; i < p_values.m_controls.size(); ++i)
        {
            if (p_values.m_blocks[i].m_active)
            {
                points.push_back(p_values.m_controls[i].flatten());
            }
        }
        return m_history(at::cat(points));
    }
}
