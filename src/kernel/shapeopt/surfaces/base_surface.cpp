#include "shapeopt/surfaces/base_surface.h"

namespace morphopt
{
    BaseSurface::BaseSurface(const std::string &p_name, bool p_updatable)
        : BaseModelComponent(p_name), m_is_updatable(p_updatable)
    {
    }

    ControlPointSurface::ControlPointSurface(const std::string &p_name, bool p_updatable, double p_size)
        : BaseSurface(p_name, p_updatable), m_init_size(p_size)
    {
    }
}
