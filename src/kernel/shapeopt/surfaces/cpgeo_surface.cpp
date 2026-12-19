#include "shapeopt/surfaces/cpgeo_surface.h"

namespace morphopt
{
    CPGEOSurface::CPGEOSurface(const std::string &p_name, bool p_updatable, double p_radius, double p_seed,
                               std::array<double, 3> p_location)
        : ControlPointSurface(p_name, p_updatable), m_r0(p_radius), m_length(0.), m_seed_size(p_seed),
          m_init_location(p_location), m_perturbation_L(-1.), m_fix_end_caps(false), m_is_sphere(true)
    {
        detail::require(p_radius > 0 && p_seed > 0, "Invalid sphere dimensions");
    }

    CPGEOSurface::CPGEOSurface(const std::string &p_name, bool p_updatable, double p_radius, double p_length,
                               double p_seed, std::array<double, 3> p_location, double p_perturbation, bool p_fixed)
        : ControlPointSurface(p_name, p_updatable), m_r0(p_radius), m_length(p_length), m_seed_size(p_seed),
          m_init_location(p_location), m_perturbation_L(p_perturbation), m_fix_end_caps(p_fixed)
    {
        detail::require(p_radius > 0 && p_length > 0 && p_seed > 0, "Invalid cylinder dimensions");
    }
}
