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
            physical = physical + ((p_values.m_controls[i] - block.m_origin) * block.m_gradient).sum();
        }
        return physical;
    }
}
