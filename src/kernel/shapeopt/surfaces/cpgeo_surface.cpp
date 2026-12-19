#include "shapeopt/surfaces/cpgeo_surface.h"

namespace morphopt
{
    CPGEOSurface::CPGEOSurface(const std::string &p_name, const Json &p_settings)
        : ControlPointSurface(p_name, p_settings.at("is_updatable").get<bool>())
    {
        using namespace detail;
        this->m_r0 = positive(p_settings, "r0");
        this->m_length = positive(p_settings, "length");
        this->m_seed_size = positive(p_settings, "seed_size");
        this->m_init_location = xyz(p_settings, "init_location");
        this->m_perturbation_L = p_settings.at("perturbation_L").get<double>();
        this->m_fix_end_caps = p_settings.at("fix_end_caps").get<bool>();
    }
}
